"""A file open with unsaved changes is never written under, said under the X11 backend.

The terminal rows are in tests/test_ai_contain_d185_apply.py: at `c` the user's hooks run in a private copy,
and when a formatter changed a file the user may apply its change.  The apply owner refuses a file that is
open in a window with unsaved text (the window would keep its text and overwrite the change at its next
save), and writes a file that is open and saved, showing the new bytes in its window.  Here the same two
rows run in a real xwpe under the headless X server; they assert on the disk, on git and on the editor's own
trace, because the box is pixels.  The same module runs under the native Wayland backend through
tests/wayland/test_ai_contain_apply_unsaved.py.  Self-skips if the X11 harness, git or --enable-ai is missing.
"""
import os
import subprocess
import sys

import pytest
from host_tools import needs
from conftest import wait_for, XWPE_BIN

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.dirname(HERE))
from test_ai_contain_git_escapes import _git, _host, _repo               # noqa: E402,F401
from test_ai_contain_round13 import _hooks                                # noqa: E402
from test_ai_contain_round11 import IDENT_ENV                             # noqa: E402
from gui_owner import REVIEW_SETTLED, box_settled                         # noqa: E402

pytestmark = needs("git")

TRACE_WAIT_S = 60.0
TRACE_NAME = "ai.trace"
RUN_TWO = "printf 'int x;\\n' > t.c && printf 'int u2;\\n' > u.c && echo ok"
FORMAT_U = "#!/bin/sh\nprintf 'int  u2 ;\\n' > u.c\ngit add u.c\n"
U_SOURCE = "int u;\n"
RUN_RESULT = "int u2;\n"
FORMATTED = "int  u2 ;\n"
BOX_SETTLED = box_settled("review-hook-apply")   # the hooks' question is drawn and has dropped what was typed before it
COMMIT_END = "changeset commit end"


def _has_ai():
    try:
        out = subprocess.run(["strings", XWPE_BIN], stdout=subprocess.PIPE, timeout=30).stdout
        return b"Alt-G AI" in out
    except Exception:
        return False


def _env():
    env = {
        "XWPE_AI_ENABLE": "1",
        "XWPE_AI_BACKEND": "mock",
        "XWPE_AI_POLICY": "auto",
        "XWPE_AI_MOCK_REPLY": "@@TURN@@".join(["TOOL run_command %s" % RUN_TWO, "DONE ran it"]),
        "XWPE_AI_TRACE": TRACE_NAME,
        "XDG_STATE_HOME": "state",
        "XWPE_TEST_FILE": "u.c",
        "XWPE_TEST_SOURCE": U_SOURCE,
    }
    env.update(IDENT_ENV)
    return env


@pytest.fixture
def repo(tmp_path):
    """The folder the editor will start in, made a git repository whose pre-commit hook formats u.c."""
    _hooks(tmp_path, {"pre-commit": FORMAT_U})
    return tmp_path


def _trace(folder):
    try:
        with open(os.path.join(str(folder), TRACE_NAME)) as fh:
            return fh.read()
    except OSError:
        return ""


def _wait_trace(folder, needle):
    wait_for(lambda: needle in _trace(folder), "the editor's trace to say %r" % needle, TRACE_WAIT_S)


def _text(folder, name):
    with open(os.path.join(str(folder), name)) as fh:
        return fh.read()


def _run_to_the_question(xwpe, folder, edit_window):
    """Ask the agent for the run, press c, answer the message prompt, and wait for the hooks' box."""
    if edit_window:
        xwpe.type("z")
    xwpe.key("alt+g")
    xwpe.key("g", delay=0.6)
    xwpe.type("run it")
    xwpe.key("Return", delay=1.0)
    _wait_trace(folder, REVIEW_SETTLED)     # a key sent at `changeset n=` is dropped: the question is not settled yet
    xwpe.key("c", delay=1.5)
    xwpe.key("Return", delay=1.5)
    _wait_trace(folder, BOX_SETTLED)        # a key sent at `box ... open` is dropped as well


# @scenario SC-ai-contain-d185-apply-unsaved
@pytest.mark.skipif(not _has_ai(), reason="xwpe built without --enable-ai")
@pytest.mark.parametrize("xwpe", [_env()], indirect=True)
def test_a_an_open_unsaved_file_is_not_applied_under_x11(repo, xwpe):
    _run_to_the_question(xwpe, repo, True)
    xwpe.key("w", delay=1.0)
    _wait_trace(repo, COMMIT_END)
    assert "answer=W applied=0" in _trace(repo), _trace(repo)[-500:]
    assert _text(repo, "u.c") == RUN_RESULT, "a change was written under a window with unsaved text"


# @scenario SC-ai-contain-d185-apply-saved
@pytest.mark.skipif(not _has_ai(), reason="xwpe built without --enable-ai")
@pytest.mark.parametrize("xwpe", [_env()], indirect=True)
def test_a_an_open_saved_file_is_applied_under_x11(repo, xwpe):
    _run_to_the_question(xwpe, repo, False)
    xwpe.key("a", delay=1.0)
    _wait_trace(repo, COMMIT_END)
    assert "answer=A applied=1" in _trace(repo), _trace(repo)[-500:]
    assert _text(repo, "u.c") == FORMATTED
