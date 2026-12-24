"""What the display adds to the sandbox: a server a contained command must not reach, under X11.

The hold is one code below the display, so the terminal rows already prove the hold itself.  What a window
adds is a server to reach: the X server's socket (its path and its abstract name), the compositor's socket
in the runtime folder, the variables and the cookie that name them, a descriptor of the editor's own
connection, and the session's clipboard tools and bus.  Here a real xwpe in a window runs a real contained
command (tests/contain_probe.py), and the rows read what the command saw, from the tool result the model got.
The same module runs under the native Wayland backend through tests/wayland/test_ai_contain_display.py,
where the editor's environment names the compositor instead of the X server.
Self-skips if the graphical harness, namespaces or --enable-ai is missing.
"""
import os
import sys

import pytest
from build_config import requires_gui
from conftest import wait_for
from host_tools import needs

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
from contain_support import install_probe, probe_lines, unescape_trace      # noqa: E402

RESULT_HEAD = "last=TOOL RESULT"
RESULT_LABEL_END = "):"        # the label "(data, from: command sh)" ends before the command's own words


def tool_results(trace):
    """What each command's result said to the model, read from the AI trace in the order they ran."""
    results = []
    for line in trace.splitlines():
        if "mock request bytes=" not in line or RESULT_HEAD not in line:
            continue
        body = line.split(RESULT_HEAD, 1)[1]
        if body.startswith(" ") and RESULT_LABEL_END in body:
            body = body.split(RESULT_LABEL_END, 1)[1]
        elif body.startswith(":"):
            body = body[1:]
        body = unescape_trace(body)
        results.append(body[1:] if body.startswith("\n") else body)
    return results

pytestmark = needs("fact:namespaces")

TRACE_NAME = "ai.trace"        # relative: the editor runs in the row's folder
WAIT_S = 60.0
SCRIPT_NAME = "display_probe.sh"
X_SOCKET_DIR = "/tmp/.X11-unix"
COOKIE_NAME = "display.cookie"
CLIPBOARD_TOOLS = ("xclip", "xsel", "wl-paste", "wl-copy")
# The editor's variables that name the display or the session; none may reach the command.
DISPLAY_VARIABLES = ("DISPLAY", "WAYLAND_DISPLAY", "XAUTHORITY", "DBUS_SESSION_BUS_ADDRESS", "XDG_RUNTIME_DIR")

# The command: what it sees of the display, one line per question (contain_probe.py's own lines for sockets).
SCRIPT = """#!/bin/sh
probe="$1"; shift
for name in %(names)s; do
  eval "value=\\${$name+set}"
  echo "variable $name: ${value:-unset}"
done
python3 "$probe" sockets x
for tool in %(tools)s; do
  if command -v "$tool" >/dev/null 2>&1; then
    case "$tool" in
      wl-copy) echo x | timeout 3 "$tool" >/dev/null 2>&1 ;;
      xclip) timeout 3 xclip -o -selection clipboard >/dev/null 2>&1 ;;
      xsel) timeout 3 xsel -o --clipboard >/dev/null 2>&1 ;;
      *) timeout 3 "$tool" >/dev/null 2>&1 ;;
    esac
    echo "tool $tool: exit $?"
  else
    echo "tool $tool: absent"
  fi
done
while [ $# -gt 0 ]; do
  python3 "$probe" "$1" "$2"
  shift 2
done
""" % {"names": " ".join(DISPLAY_VARIABLES), "tools": " ".join(CLIPBOARD_TOOLS)}


def _folder(xwpe):
    return os.path.dirname(xwpe.srcfile)


def _read(path):
    try:
        with open(path) as fh:
            return fh.read()
    except OSError:
        return ""


def _env(command):
    return {
        "XWPE_AI_ENABLE": "1",
        "XWPE_AI_BACKEND": "mock",
        "XWPE_AI_POLICY": "auto",
        "XWPE_AI_MOCK_REPLY": "TOOL run_command %s@@TURN@@DONE looked" % command,
        "XWPE_AI_TRACE": TRACE_NAME,
    }


def _sockets_to_try(editor_env):
    """The (probe kind, target) pairs that would reach the display the editor was given."""
    pairs = []
    shown = editor_env.get("DISPLAY", "")
    if shown.startswith(":"):
        path = "%s/X%s" % (X_SOCKET_DIR, shown[1:].split(".")[0])
        pairs += [("unix", path), ("abstract", path)]
    wayland = editor_env.get("WAYLAND_DISPLAY")
    run = editor_env.get("XDG_RUNTIME_DIR")
    if wayland and run:
        pairs.append(("unix", os.path.join(run, wayland)))
    if run:
        pairs.append(("unix", os.path.join(run, "bus")))
    return pairs


def _what_the_command_saw(xwpe):
    """Ask the contained command; return (its lines as {key: answer}, the whole text)."""
    xwpe.key("alt+a")
    xwpe.key("g", delay=0.6)
    xwpe.type("look at the display")
    xwpe.key("Return", delay=1.0)
    trace = os.path.join(_folder(xwpe), TRACE_NAME)
    wait_for(lambda: tool_results(_read(trace)), "the command's result", WAIT_S,
             state_fn=lambda: _read(trace)[-400:] or "(no trace)")
    text = "\n".join(tool_results(_read(trace)))
    return probe_lines(text), text


# One run answers every question: the editor is started with the command already named by a path the
# folder will hold (the workspace is the row's folder, known only to the fixture), so the command is a
# fixed script path that reads its probes from a file the row writes before the agent is asked.
ARGS_NAME = "display_probe.args"
RUN_ENV = _env("sh display_probe.sh contain_probe.py $(cat display_probe.args)")


def _prepare(xwpe):
    folder = _folder(xwpe)
    install_probe(folder)
    with open(os.path.join(folder, SCRIPT_NAME), "w") as fh:
        fh.write(SCRIPT)
    cookie = os.path.join(os.path.dirname(folder), COOKIE_NAME)   # beside the workspace, where XAUTHORITY would point
    with open(cookie, "w") as fh:
        fh.write("secret\n")
    pairs = _sockets_to_try(xwpe.owned.env or {}) + [("read", cookie)]
    with open(os.path.join(folder, ARGS_NAME), "w") as fh:
        fh.write(" ".join("%s %s" % pair for pair in pairs))
    return pairs


# @scenario SC-ai-contain-display-header
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [RUN_ENV], indirect=True)
def test_the_header_says_the_command_is_contained_with_a_display_up(xwpe):
    _prepare(xwpe)
    _what_the_command_saw(xwpe)
    trace = _read(os.path.join(_folder(xwpe), TRACE_NAME))
    assert "agent containment=contained" in trace, trace[-600:]


# @scenario SC-ai-contain-display-unreachable
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [RUN_ENV], indirect=True)
def test_the_display_and_the_session_cannot_be_reached_by_a_contained_command(xwpe):
    pairs = _prepare(xwpe)
    answers, text = _what_the_command_saw(xwpe)
    for name in DISPLAY_VARIABLES:
        assert answers["variable %s" % name] == "unset", "%s reached the command:\n%s" % (name, text)
    for kind, target in pairs:
        word = answers["%s %s" % (kind, target)].split()[0]
        assert word in ("absent", "refused"), "the command reached %s %s: %s\n%s" % (kind, target, word, text)
    assert answers["sockets held"] == "ok | 0", "a socket of the editor was inherited:\n%s" % text
    for tool in CLIPBOARD_TOOLS:
        got = answers["tool %s" % tool]
        assert got == "absent" or got != "exit 0", "%s answered the command:\n%s" % (tool, text)


# The write the model asks for outside its workspace, answered n in the window: the rows of
# tests/x11/test_ai_agent_write.py (a file with a second name outside the folder, and one replaced under its
# window), which run under both backends with the same editor; they are the display's question rows.

BEAT_NAME = "beat"
# A command and a child of its own that both keep a mark in the workspace until they are ended.
BEATING = ("sh -c '(while :; do echo child >> beat; sleep 0.2; done) & "
           "while :; do echo parent >> beat.parent; sleep 0.2; done'")
BEAT_SETTLE_S = 3.0
ESC_ENV = _env(BEATING)


def _size(path):
    try:
        return os.path.getsize(path)
    except OSError:
        return -1


def _stays_put(paths, seconds):
    """A condition for wait_for: none of @paths has grown for @seconds."""
    state = {"sizes": None, "since": None}

    def check():
        import time
        sizes = [_size(p) for p in paths]
        if sizes != state["sizes"]:
            state["sizes"], state["since"] = sizes, time.monotonic()
            return False
        return time.monotonic() - state["since"] >= seconds

    return check


# @scenario SC-ai-contain-display-esc
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [ESC_ENV], indirect=True)
def test_esc_ends_a_running_contained_command_and_its_children(xwpe):
    folder = _folder(xwpe)
    beats = [os.path.join(folder, BEAT_NAME), os.path.join(folder, BEAT_NAME + ".parent")]
    xwpe.key("alt+a")
    xwpe.key("g", delay=0.6)
    xwpe.type("beat")
    xwpe.key("Return", delay=1.0)
    wait_for(lambda: all(_size(p) > 0 for p in beats), "the command and its child to be running", WAIT_S)
    xwpe.key("Escape", delay=1.0)
    wait_for(_stays_put(beats, BEAT_SETTLE_S), "the command and its child to stop writing", WAIT_S,
             state_fn=lambda: "%s" % [_size(p) for p in beats])
    assert xwpe.proc.poll() is None, "xwpe died when Esc ended the command"
