"""What the user is asked to allow was shown to them to its last byte, under
X11/Xft (and under native Wayland through the twin of this module).

The terminal rows are in tests/test_ai_tool_line_asked.py, which read the
screen.  The graphical harness cannot read the text of a box without a
screenshot search, so these rows read the editor's own decisions, which it
traces: "box approve open rows=N" says the paging box opened, and "box approve
key=Y refused unshown=1" says a y was taken for nothing because the box's last
row had not been on the screen.  A command is run exactly when y came after the
last page.  Self-skips if the graphical harness or --enable-ai is missing.
"""
import pytest
from conftest import wait_for
from gui_owner import asked
from test_question_typeahead import Held, WAIT_S, _env, _has_ai

HEAD = "printf A > headword;"
TAIL = " printf B > tailword"
# Long enough to need more than one page of the box on any screen the harness
# opens; short enough to stay inside what a tool line holds.
LONG_BYTES = 9000
# Whatever the box's height, this many PgDn reach its last page.
PAGES_MAX = 30
Y_BURST = 20


def _command(size):
    """A shell command of exactly `size` bytes: one file first, one last."""
    filler = size - len(HEAD) - len(TAIL)
    return HEAD + (" true;" * (filler // 6)) + (" " * (filler % 6)) + TAIL


def _env_for(size):
    reply = "TOOL run_command %s@@TURN@@DONE ok" % _command(size)
    return _env(reply, "approve", "ask")


def _settled(h):
    wait_for(lambda: asked("approve") in h.ui(), "the question to settle", WAIT_S)


# @scenario SC-ai-tool-line-A1
@pytest.mark.skipif(not _has_ai(), reason="xwpe built without --enable-ai")
@pytest.mark.parametrize("xwpe", [_env_for(784)], indirect=True, ids=["784-bytes"])
def test_a_784_byte_command_is_asked_whole_and_y_runs_it(xwpe):
    h = Held(xwpe)
    h.start_run("run it", "approve")
    h.release()
    _settled(h)
    xwpe.key("y", delay=0.5)
    wait_for(lambda: "agent done" in h.ai(), "the run to end", WAIT_S)
    assert "approval refused" not in h.ai(), h.ai()
    assert h.made("headword") and h.made("tailword"), h.ai()


# @scenario SC-ai-tool-line-A2
@pytest.mark.skipif(not _has_ai(), reason="xwpe built without --enable-ai")
@pytest.mark.parametrize("xwpe", [_env_for(LONG_BYTES)], indirect=True, ids=["long"])
def test_y_before_the_last_page_runs_nothing_and_y_after_it_runs_all(xwpe):
    h = Held(xwpe)
    h.start_run("run it", "approve")
    h.release()
    wait_for(lambda: "box approve open" in h.ai(), "the paging box to open", WAIT_S)
    _settled(h)
    for _ in range(Y_BURST):
        xwpe.key("y", delay=0.05)
    wait_for(lambda: "box approve key=Y refused" in h.ai(),
             "the box to refuse a y before its last page", WAIT_S)
    assert "box approve answer" not in h.ai(), h.ai()
    assert not h.made("headword") and not h.made("tailword"), "y ran a command nobody had read"
    for _ in range(PAGES_MAX):
        xwpe.key("Next", delay=0.15)
    xwpe.key("y", delay=0.5)
    wait_for(lambda: "agent done" in h.ai(), "the run to end", WAIT_S)
    assert h.made("headword") and h.made("tailword"), h.ai()


# @scenario SC-ai-tool-line-A2
@pytest.mark.skipif(not _has_ai(), reason="xwpe built without --enable-ai")
@pytest.mark.parametrize("xwpe", [_env_for(LONG_BYTES)], indirect=True, ids=["long"])
def test_n_on_the_first_page_runs_nothing(xwpe):
    h = Held(xwpe)
    h.start_run("run it", "approve")
    h.release()
    wait_for(lambda: "box approve open" in h.ai(), "the paging box to open", WAIT_S)
    _settled(h)
    xwpe.key("n", delay=0.5)
    wait_for(lambda: "agent done" in h.ai(), "the run to end", WAIT_S)
    assert not h.made("headword") and not h.made("tailword"), "a denied command ran"
