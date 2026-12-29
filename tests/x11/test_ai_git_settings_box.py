"""The question about a change of the repository's settings, under the X11/Xft backend.

The terminal rows are in tests/test_ai_git_asked.py, which reads the box from the screen.  A graphical row
cannot, so it answers the box the three ways a user does here (y, n, a click on the close mark, placed by the
editor's own layout trace) and asserts on the repository and on what the session's git was told.  The same
module runs under the native Wayland backend through tests/wayland/test_ai_git_settings_box.py.  Self-skips if
the graphical harness, --enable-ai, --enable-ai-agent-host or the namespaces are missing.
"""
import os
import pathlib
import re
import sys

import pytest
from build_config import requires_gui
from conftest import wait_for
from host_tools import needs

import gui_owner
import host_git

pytestmark = needs("fact:namespaces", "fact:open-network")

#: A setting that names a program: the box marks it, and the watch would name it were it not his own.
ACT = "git config core.fsmonitor ./evil"
TOLD = "git config: "                                            # how the pane says what was written
NOTICED = "was added or changed since the session began"         # how the watch names somebody else's

TRACE_WAIT_S = 60.0
AI_SUFFIX = ".ai.trace"
UI_SUFFIX = ".ui.trace"
BOX_SETTLED = gui_owner.box_settled("git-settings-box")
PLACED = re.compile(r"layout placed the review box at (\d+),(\d+) (\d+)x(\d+)")
CELL_W, CELL_H = 8, 17
CLOSE_FROM_RIGHT = 3          # the close mark's column, counted from the box's right edge
IDENT = {"GIT_AUTHOR_NAME": "t", "GIT_AUTHOR_EMAIL": "t@t", "GIT_COMMITTER_NAME": "t", "GIT_COMMITTER_EMAIL": "t@t"}
#: The stand-in engine: it runs the plant once, says so, and stays until the row writes into the pipe.
ENGINE = """\
import json, os, subprocess, sys, threading
WS = os.path.dirname(os.path.abspath(__file__))

def emit(o):
    sys.stdout.write(json.dumps(o) + "\\n"); sys.stdout.flush()

def stopper():
    with open(WS + "/stop.now") as word:
        word.read()
    os._exit(0)

sys.stdin.readline()
done = subprocess.run(["sh", WS + "/plant.sh"], capture_output=True, text=True, cwd=WS)
open(WS + "/plant.out", "w").write(done.stdout + done.stderr)
emit({"type": "system", "subtype": "init", "session_id": "m"})
emit({"type": "result", "subtype": "success", "is_error": False, "result": "ready"})
os.mkfifo(WS + "/stop.now")
open(WS + "/engine.up", "w").write("up")
threading.Thread(target=stopper, daemon=True).start()
while sys.stdin.readline():
    pass
"""


def _env_for(tmp_path):
    """The repository, the stand-in engine and its plant in the row's folder; the traces beside it."""
    home = gui_owner.beside_row(tmp_path, ".hosthome")
    os.makedirs(home, exist_ok=True)
    (tmp_path / "t.c").write_text("int x;\n")
    for args in (["init", "-q", "-b", "master"], ["add", "t.c"], ["commit", "-q", "-m", "seed"]):
        host_git.run(["-C", str(tmp_path), *args], home=home, extra=IDENT, check=True)
    (tmp_path / "engine.py").write_text(ENGINE)
    (tmp_path / "plant.sh").write_text(ACT + "; echo act=$?")
    return {"XWPE_AI_HOST_CMD": "%s %s" % (sys.executable, tmp_path / "engine.py"),
            "XWPE_AI_TRACE": gui_owner.beside_row(tmp_path, AI_SUFFIX),
            "XWPE_UI_TRACE": gui_owner.beside_row(tmp_path, UI_SUFFIX),
            "XDG_STATE_HOME": gui_owner.beside_row(tmp_path, ".state")}


ENV = {"XWPE_AI_ENABLE": "1", "XWPE_AI_AGENT_ENGINE": "claude-code", "XWPE_TEST_ENV_FOR": _env_for}


def _folder(xwpe):
    return pathlib.Path(os.path.dirname(xwpe.srcfile))


def _read(path):
    path = pathlib.Path(path)
    return path.read_text() if path.exists() else ""


def _ai_trace(xwpe):
    return _read(gui_owner.beside_row(_folder(xwpe), AI_SUFFIX))


def _click_the_close_mark(xwpe):
    placed = PLACED.findall(_read(gui_owner.beside_row(_folder(xwpe), UI_SUFFIX)))
    left, top, width, _ = (int(n) for n in placed[-1])
    xwpe.click((left + width - CLOSE_FROM_RIGHT) * CELL_W + CELL_W // 2, top * CELL_H + CELL_H // 2)


ANSWERS = {
    "y": (lambda xwpe: xwpe.key("y", delay=0.8), True),
    "n": (lambda xwpe: xwpe.key("n", delay=0.8), False),
    "close-mark": (_click_the_close_mark, False),
}


@requires_gui("enable-ai", "enable-ai-agent-host")
@pytest.mark.parametrize("answer", list(ANSWERS))
@pytest.mark.parametrize("xwpe", [ENV], indirect=True)
def test_the_box_is_answered_by_key_and_by_its_close_mark(xwpe, answer):
    act, allowed = ANSWERS[answer]
    folder = _folder(xwpe)
    config = folder / ".git" / "config"
    before = config.read_text()
    xwpe.key("alt+a")
    xwpe.key("g", delay=0.6)
    xwpe.type("go")
    xwpe.key("Return", delay=1.0)
    wait_for(lambda: BOX_SETTLED in _ai_trace(xwpe), "the box to take keys", TRACE_WAIT_S)
    assert config.read_text() == before, "written before the answer"
    act(xwpe)
    wait_for(lambda: (folder / "engine.up").exists(), "the plant's end", TRACE_WAIT_S)
    (folder / "stop.now").write_text("")
    wait_for(lambda: "host end" in _ai_trace(xwpe), "the end of the session", TRACE_WAIT_S)
    out = _read(folder / "plant.out")
    assert ("act=0" in out) == allowed and ("act=1" in out) != allowed, out
    assert (config.read_text() != before) == allowed, config.read_text()
    assert ("fsmonitor" in config.read_text()) == allowed, config.read_text()
    assert (TOLD in _ai_trace(xwpe)) == allowed, _ai_trace(xwpe)[-900:]
    assert NOTICED not in _ai_trace(xwpe), _ai_trace(xwpe)[-900:]
