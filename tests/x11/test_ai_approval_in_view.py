"""An approval is answered only while its question is whole on the screen,
under X11/Xft (and under native Wayland through the twin of this module).

The terminal rows are in tests/test_ai_approval_in_view.py, which read the
screen.  The graphical harness cannot read the pane's text without a
screenshot search, so these rows read the editor's own decision, which it
traces: "approval fit rows=R room=M" says how many rows the question needs
and how many the pane has, and "approval refused" says the question ended
unanswered.  Keys are typed before the question appears, and the editor then
writes a note under the keys line; so when the question needs every row the
pane has (R == M) the note pushes its first row out, and the editor must end
it with the refusal.  A command is run exactly when its question was not
refused.  The sizes run from a few rows to more than the pane holds, so one
of them lands on the exact fit whatever the pane's height; the row of that
size is the one that fails if the in-view test is left out.  That the first
row of the question is really visible in the graphical pane is checked by
hand: see the approval line of the manual checklist in WAYLAND-TESTING.txt.
Self-skips if the graphical harness or --enable-ai is missing.
"""
import re

import pytest
from build_config import requires_gui
from conftest import wait_for
from test_question_typeahead import Held, WAIT_S, _env

HEAD = "printf A > seen;"
TAIL = " printf Z > tail"
# One row per 41 bytes: from a few rows up to the 17 rows the graphical pane
# has, so the editor reaches the question's hold (a command that does not fit
# is refused before it, the terminal rows cover that).  Every row count up to
# the pane's is met at least once, the full pane (690 bytes) included.
SIZES = list(range(120, 720, 30))


WORD = 40


def _fill_letter(size):
    """The letter the words of the command of this size are made of: one
    letter per size, so the commands differ from their first word on.  The run
    ends as a loop when it asks the same command again (the editor compares
    the first 300 characters), and the sizes must not look like one."""
    return chr(ord("a") + SIZES.index(size) % 26)


def _command(size):
    """A command of exactly `size` bytes whose words are so long that the pane
    holds one to a row: the rows it needs grow with its size at about one row
    per 41 bytes, so a short command already fills the pane."""
    rest = size - len(HEAD) - len(TAIL)
    words = ""
    letter = _fill_letter(size)
    while rest >= 2:
        n = min(WORD, rest - 1)
        words += " " + letter * n
        rest -= n + 1
    return HEAD + words + (" " * rest) + TAIL


def _env_for(size):
    reply = "TOOL run_command %s@@TURN@@DONE ok" % _command(size)
    return _env(reply, "approve", "ask")


# @scenario SC-ai-agent-17
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [_env_for(s) for s in SIZES], indirect=True,
                         ids=["%d-bytes" % s for s in SIZES])
def test_a_command_runs_only_when_its_question_was_whole(xwpe):
    h = Held(xwpe)
    h.start_run("run it", "approve")
    xwpe.type("zz")
    h.release()
    wait_for(lambda: "approval fit rows=" in h.ai() or "approval refused" in h.ai(),
             "the question's fit, or its refusal", WAIT_S)
    wait_for(lambda: "ask approve dropped=" in h.ui() or "approval refused" in h.ai(),
             "the question to settle, or its refusal", WAIT_S)
    # The two letters were typed while the run worked, so the question takes no
    # answer until the user opens it with Alt-A O.
    wait_for(lambda: "question settled" in h.ai() or "approval refused" in h.ai(),
             "the question on the screen, or its refusal", WAIT_S)
    if "approval refused" not in h.ai():
        assert "question opens unarmed" in h.ai(), h.ai()
        xwpe.key("alt+a")
        xwpe.key_now("o")
        wait_for(lambda: "question armed" in h.ai() or "approval refused" in h.ai(),
                 "the question to take answers, or its refusal", WAIT_S)
    xwpe.key("y", delay=0.5)
    wait_for(lambda: "agent done" in h.ai(), "the run to end", WAIT_S)
    refused ="approval refused" in h.ai()
    fit = re.search(r"approval fit rows=(\d+) room=(\d+)", h.ai())
    if fit and int(fit.group(1)) == int(fit.group(2)):
        assert refused, "the typed-ahead note pushed the question out, yet y ran it:\n" + h.ai()
    assert h.made("seen") != refused, h.ai()
    assert h.made("tail") != refused, h.ai()


def _denied_env_for(size):
    reply = "TOOL run_command %s@@TURN@@DONE ok" % _command(size)
    return _env(reply, "approve", "ask")


# @scenario SC-ai-agent-17
@requires_gui("enable-ai")
@pytest.mark.parametrize("xwpe", [_denied_env_for(s) for s in SIZES], indirect=True,
                         ids=["%d-bytes" % s for s in SIZES])
def test_a_size_fills_the_pane_exactly(xwpe, request):
    """The rows above test the in-view check at the size that fills the pane
    exactly; a taller pane that no size reached would let them all pass
    without testing it.  Each size is asked on its own, denied, and the
    editor's fit line must show a question that needs no more than the room;
    the longest size must need exactly the room (lengthen SIZES when the pane
    is taller).  The sizes were one run that asked every size in turn, which
    took the sum of their time in one row."""
    size = SIZES[request.node.callspec.indices["xwpe"]]
    h = Held(xwpe)
    h.start_run("run it", "approve")
    h.release()
    wait_for(lambda: "ask approve dropped=" in h.ui(), "the question to be shown", WAIT_S)
    xwpe.key("n", delay=0.4)
    wait_for(lambda: "agent done" in h.ai(), "the run to end", WAIT_S)
    fit = re.search(r"approval fit rows=(\d+) room=(\d+)", h.ai())
    assert fit, "no fit line for %d bytes:\n%s" % (size, h.ai())
    rows, room = int(fit.group(1)), int(fit.group(2))
    assert rows <= room, "%d bytes needed %d rows of %d" % (size, rows, room)
    if size == SIZES[-1]:
        assert rows == room, "the longest size did not fill the pane exactly (lengthen SIZES): %d of %d" % (rows, room)
