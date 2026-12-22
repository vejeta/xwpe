"""The setting for names in commands under X11: the box "Names in commands" and the first-use notice.

Options > AI has a box under "Web access", with its own key (Alt-N).  Clearing it and pressing Ok
writes `AIContainLookups : off` into the user's own xwperc, which is the ground truth these rows
read.  The first-use web notice names what commands can do with names, and the editor's trace says
which wording was in force.  The same module runs under the native Wayland backend through
tests/wayland/test_ai_contain_lookups.py.
"""
import os

import pytest

from build_config import requires_gui
from conftest import changed_pixels, wait_for

POLL_S = 0.1
WAIT_S = 20.0
DIALOG_MIN_PIXELS = 2000
TRACE_NAME = "ai.trace"       # relative: the editor runs in the row's folder
AI_ENV = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XDG_CONFIG_HOME": ""}
NOTICE_ENV = dict(AI_ENV, XWPE_AI_POLICY="auto", XWPE_AI_TRACE=TRACE_NAME,
                  XWPE_AI_MOCK_REPLY="TOOL web_search xwpe editor@@TURN@@ANSWER")
NOTICE_OFF_ENV = dict(NOTICE_ENV, XWPE_AI_CONTAIN_LOOKUPS="off")


def folder_of(xwpe):
    """The folder the editor started in, which is also its home."""
    return os.path.dirname(xwpe.srcfile)


def read_text(path):
    try:
        with open(path) as fh:
            return fh.read()
    except OSError:
        return ""


# @scenario SC-ai-contain-lookups-box-gui
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [AI_ENV], indirect=True)
def test_clearing_names_in_commands_by_its_key_saves_off(xwpe):
    before = xwpe.screenshot()
    xwpe.menu("o", "i", delay=1.0)
    assert changed_pixels(before, xwpe.screenshot()) > DIALOG_MIN_PIXELS, "the AI settings dialog did not appear"
    xwpe.key("alt+n", delay=0.6)
    xwpe.key("alt+o", delay=1.0)
    path = os.path.join(folder_of(xwpe), ".config", "xwpe", "xwperc")
    wait_for(lambda: "AIContainLookups : off" in read_text(path).splitlines(),
             "the config file to say AIContainLookups : off", WAIT_S, poll=POLL_S,
             state_fn=lambda: read_text(path) or "(no file)")


def ask_for_the_web(xwpe):
    xwpe.key("alt+a")
    xwpe.key("a", delay=0.6)
    xwpe.type("what is new?")
    xwpe.key("Return", delay=1.0)


def wait_notice(xwpe, wording):
    trace = os.path.join(folder_of(xwpe), TRACE_NAME)
    wait_for(lambda: wording in read_text(trace), "the trace to say %r" % wording, WAIT_S, poll=POLL_S,
             state_fn=lambda: read_text(trace) or "(no trace)")


# @scenario SC-ai-contain-lookups-notice-gui
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [NOTICE_ENV], indirect=True)
def test_the_first_use_notice_says_names_are_looked_up_when_they_are(xwpe):
    ask_for_the_web(xwpe)
    wait_notice(xwpe, "web notice lookups=on")


# @scenario SC-ai-contain-lookups-notice-off-gui
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [NOTICE_OFF_ENV], indirect=True)
def test_the_first_use_notice_says_so_when_lookups_are_off(xwpe):
    ask_for_the_web(xwpe)
    wait_notice(xwpe, "web notice lookups=off")
