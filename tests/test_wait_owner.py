"""The owner's APIs for durations (tests/gui_owner.py): what a row hands the
product, how a measured time is bounded, how a file time is made."""
import os
import pty
import shutil
import threading

import pyte
import pytest

import gui_owner
import procinfo
import wpe_driver
from edit_model import oracle
from host_tools import needs
from test_wait_scale import (  # noqa: F401  (clock is the fixture the rows use)
    TransientSession, at_scale, clock, use_clock)


def test_a_seconds_duration_is_stretched_and_rounded_up(monkeypatch):
    monkeypatch.setenv(gui_owner.WAIT_SCALE_VAR, "2.5")
    assert gui_owner.product_duration("XWPE_DEBUG_ANSWER_TIMEOUT", 2) == "5"
    monkeypatch.setenv(gui_owner.WAIT_SCALE_VAR, "1.2")
    assert gui_owner.product_duration("XWPE_DEBUG_ANSWER_TIMEOUT", 2) == "3"


def test_a_milliseconds_duration_is_stretched_and_rounded(monkeypatch):
    monkeypatch.setenv(gui_owner.WAIT_SCALE_VAR, "3")
    assert gui_owner.product_duration("XWPE_AI_MOCK_DELAY_MS", 5000) == "15000"


def test_a_name_that_is_no_product_duration_is_refused():
    with pytest.raises(ValueError, match="not a duration"):
        gui_owner.product_duration("XWPE_KEYS", 1)


def test_a_value_above_the_products_maximum_is_refused(monkeypatch):
    monkeypatch.setenv(gui_owner.WAIT_SCALE_VAR, "1")
    with pytest.raises(ValueError, match="maximum"):
        gui_owner.product_duration("XWPE_DEBUG_ANSWER_TIMEOUT", 10 ** 6)


def test_the_names_are_read_from_the_sources_including_headers_and_stubs():
    names = gui_owner.product_duration_names()
    for name in ("XWPE_DEBUG_ANSWER_TIMEOUT", "XWPE_AI_MOCK_DELAY_MS",
                 "XWPE_AI_TIMEOUT", "XWPE_AI_TOOL_TIMEOUT",
                 "XWPE_STUB_CONTINUE_DELAY_S", "XWPE_STUB_QUIT_NAP_S"):
        assert name in names, name
    assert "XWPE_WL_UIDUMP_AFTER" not in names


def test_an_option_line_for_a_duration_option_is_scaled(monkeypatch):
    monkeypatch.setenv(gui_owner.WAIT_SCALE_VAR, "3")
    assert gui_owner.product_option_line("AIToolTimeout", 2) == "AIToolTimeout : 6\n"
    with pytest.raises(ValueError):
        gui_owner.product_option_line("AIModel", 2)


def test_an_elapsed_time_over_its_scaled_bound_names_the_measure(monkeypatch):
    monkeypatch.setenv(gui_owner.WAIT_SCALE_VAR, "2")
    import time
    start = time.monotonic() - 3.0
    assert gui_owner.elapsed_within(start, 2, "the call") >= 3.0
    with pytest.raises(gui_owner.OwnerTimeout, match="the call took"):
        gui_owner.elapsed_within(start, 1, "the call")


def test_a_file_time_is_taken_from_the_files_own_clock(tmp_path):
    path = tmp_path / "f"
    path.write_text("x")
    os.utime(path, (1000, 1000))
    assert gui_owner.file_time_from(str(path), 5) == 1005


# ---- wait_trace: a wait for a trace line reads the editor ------------------
# On test_wait_scale's clock, which moves only when the driver reads the
# session, so these rows take no real time.

# The look at which the trace of the first row holds its needle, and the
# number of looks it allows before it says the wait never read.
LOOKS_CAP = 3
TRACE_NEEDLE = "changeset n="
SCALE_OF_THE_NEVER_ROW = 2
SECONDS_OF_THE_NEVER_ROW = 1.0


# @scenario SC-harness-trace-wait-W2a
def test_a_trace_wait_reads_the_editor_before_each_look(monkeypatch, clock, tmp_path):
    """Before each look at the trace the session is read once, for a turn.

    The row hands the wait a trace that holds its needle at the third look
    and gives up at LOOKS_CAP looks.  Red when the turn of the wait is a
    sleep (the clock does not move between two looks)."""
    looks = []

    def trace_text(path):
        looks.append(clock.waited)
        assert len(looks) <= LOOKS_CAP, \
            "looked %d times and still not found: %s" % (len(looks), looks)
        return TRACE_NEEDLE if len(looks) == LOOKS_CAP else ""

    monkeypatch.setattr(gui_owner, "trace_text", trace_text)
    assert wpe_driver.wait_trace(clock, tmp_path / "t", TRACE_NEEDLE, 60) is True
    turn = wpe_driver.TURN_S
    assert looks == pytest.approx([turn * n for n in range(1, LOOKS_CAP + 1)]), \
        "the session was not read once before each look: %s" % looks


# Looks a wait that never finds its line may take on the fake clock: more
# than the longest row needs (5 turns), so a wait whose turn does not move the
# clock fails by this assertion and not by the row's budget.
NEVER_LOOKS_CAP = 20


def _cap_the_looks(monkeypatch):
    """Count the looks wait_trace takes at the trace (still reading the real
    file) and fail after NEVER_LOOKS_CAP of them."""
    real = gui_owner.trace_text
    looks = []

    def trace_text(path):
        looks.append(path)
        assert len(looks) <= NEVER_LOOKS_CAP, \
            "%d looks and the clock did not reach the end" % len(looks)
        return real(path)

    monkeypatch.setattr(gui_owner, "trace_text", trace_text)


# @scenario SC-harness-trace-wait-W2b
def test_a_trace_wait_for_a_line_that_never_comes_lasts_its_scaled_seconds(
        monkeypatch, clock, tmp_path):
    """False, no sooner than the seconds times the scale on the session's
    own clock, and the row clock names what it was waiting for."""
    monkeypatch.setenv(gui_owner.WAIT_SCALE_VAR, str(SCALE_OF_THE_NEVER_ROW))
    (tmp_path / "t").write_text("nothing of the awaited line\n")
    _cap_the_looks(monkeypatch)
    assert wpe_driver.wait_trace(clock, tmp_path / "t", TRACE_NEEDLE,
                                 SECONDS_OF_THE_NEVER_ROW) is False
    assert clock.waited >= SECONDS_OF_THE_NEVER_ROW * SCALE_OF_THE_NEVER_ROW
    assert TRACE_NEEDLE in gui_owner.ROW_CLOCK.last_wait, \
        gui_owner.ROW_CLOCK.last_wait


# @scenario SC-harness-trace-wait-W2c
def test_a_trace_wait_for_two_lines_is_not_met_by_one(monkeypatch, clock, tmp_path):
    """`count` counts the needle's occurrences in the text: one is not two,
    two are."""
    monkeypatch.setenv(gui_owner.WAIT_SCALE_VAR, "1")
    trace = tmp_path / "t"
    trace.write_text(TRACE_NEEDLE + "1\n")
    _cap_the_looks(monkeypatch)
    assert wpe_driver.wait_trace(clock, trace, TRACE_NEEDLE, 1.0, count=2) is False
    trace.write_text(TRACE_NEEDLE + "1\n" + TRACE_NEEDLE + "2\n")
    assert wpe_driver.wait_trace(clock, trace, TRACE_NEEDLE, 1.0, count=2) is True


# ---- wait_box_keys: the box reads keys once its settle line is there -------
# Also on the fake clock, so no row takes real time.

BOX_OPEN_LINE = "box diff-box open rows=3\n"
BOX_SETTLED_LINE = gui_owner.box_settled("diff-box") + "\n"
BOX_WAIT_SECONDS = 1.0


# @scenario SC-harness-trace-wait-K1
def test_the_box_wait_ends_on_the_settle_line_counted_not_on_the_open_line(
        monkeypatch, clock, tmp_path):
    """The open line alone does not end the wait, and `count` counts the
    settle lines: one is not two, two are.  Red when the helper ignores
    `count`; K3 is red when it takes any line."""
    monkeypatch.setenv(gui_owner.WAIT_SCALE_VAR, "1")
    trace = tmp_path / "t"
    _cap_the_looks(monkeypatch)
    trace.write_text(BOX_OPEN_LINE)
    with pytest.raises(AssertionError):
        wpe_driver.wait_box_keys(clock, trace, gui_owner.box_settled("diff-box"),
                                 BOX_WAIT_SECONDS)
    trace.write_text(BOX_OPEN_LINE + BOX_SETTLED_LINE)
    with pytest.raises(AssertionError):
        wpe_driver.wait_box_keys(clock, trace, gui_owner.box_settled("diff-box"),
                                 BOX_WAIT_SECONDS, count=2)
    wpe_driver.wait_box_keys(clock, trace, gui_owner.box_settled("diff-box"),
                             BOX_WAIT_SECONDS)
    trace.write_text(BOX_OPEN_LINE + BOX_SETTLED_LINE + BOX_SETTLED_LINE)
    wpe_driver.wait_box_keys(clock, trace, gui_owner.box_settled("diff-box"),
                             BOX_WAIT_SECONDS, count=2)


# @scenario SC-harness-trace-wait-K2
def test_the_box_wait_raises_with_the_trace_tail_when_the_line_never_comes(
        monkeypatch, clock, tmp_path):
    """It raises instead of returning False, so a row that forgets to read the
    answer cannot send its key anyway, and the message holds the trace's
    tail."""
    monkeypatch.setenv(gui_owner.WAIT_SCALE_VAR, "1")
    trace = tmp_path / "t"
    trace.write_text("the last words of the trace\n")
    _cap_the_looks(monkeypatch)
    with pytest.raises(AssertionError, match="the last words of the trace"):
        wpe_driver.wait_box_keys(clock, trace, gui_owner.REVIEW_SETTLED,
                                 BOX_WAIT_SECONDS)


# @scenario SC-harness-trace-wait-K3
@pytest.mark.parametrize("line", ["changeset n=", "changeset n=1",
                                  "box diff-box open", "agent done", ""])
def test_the_box_wait_refuses_a_line_outside_the_vocabulary(clock, tmp_path, line):
    """The open line `changeset n=` cannot be written as the line to wait for:
    only the three settle forms are."""
    with pytest.raises(ValueError, match="not a settle line"):
        wpe_driver.wait_box_keys(clock, tmp_path / "t", line, BOX_WAIT_SECONDS)


@pytest.mark.parametrize("line", [gui_owner.REVIEW_SETTLED,
                                  gui_owner.box_settled("review-hook-each"),
                                  gui_owner.asked("approve"),
                                  gui_owner.asked("error box"),
                                  gui_owner.box_settled("error box")])
def test_the_box_wait_takes_the_three_settle_forms(monkeypatch, clock, tmp_path, line):
    monkeypatch.setenv(gui_owner.WAIT_SCALE_VAR, "1")
    trace = tmp_path / "t"
    trace.write_text(line + "\n")
    wpe_driver.wait_box_keys(clock, trace, line, BOX_WAIT_SECONDS)


# ---- the owner's turn reads the terminals that asked to be read ------------

STAND_IN_WORDS = b"what the other editor wrote"
STAND_IN_SECONDS = "30"
OTHER_EDITOR_WAIT_S = 5
LOOKS_OF_A_CLOSED_TERMINAL_CAP = 50
CLOSED_WAIT_S = 1.0
REUSED_NUMBER_WAIT_S = 1.0


def _pty_for(request):
    """A pty whose two ends are closed with the row."""
    master, slave = pty.openpty()
    request.addfinalizer(lambda: _close_quietly(master))
    request.addfinalizer(lambda: _close_quietly(slave))
    return master, slave


def _close_quietly(fd):
    """Close @fd; closing it twice is not an error."""
    try:
        os.close(fd)
    except OSError:
        pass


def _stand_in_on_a_terminal(request, tmp_path, on_output, read_in_waits):
    """Start `sleep` on a pty through the owner, the way a driver starts an
    editor; return the pty's slave end, which the row writes to as the
    editor would."""
    master, slave = _pty_for(request)
    home = tmp_path / "home"
    home.mkdir()
    gui_owner.Terminal.start(
        gui_owner.current(), shutil.which("sleep"), [STAND_IN_SECONDS],
        str(tmp_path), str(home), master, slave, label=request.node.nodeid,
        request=request, on_output=on_output, read_in_waits=read_in_waits)
    return slave


# @scenario SC-harness-trace-wait-W4
def test_a_wait_on_one_session_reads_the_terminal_of_another_editor(
        request, clock, tmp_path):
    """A row with two editors that waits on one reads the other: what the
    other writes reaches its driver during the wait, so it is never left
    blocked in a write.  Red when `wait_until` does not read the other
    terminals the owner holds (M10)."""
    chunks = []
    slave = _stand_in_on_a_terminal(request, tmp_path, chunks.append, True)
    os.write(slave, STAND_IN_WORDS)
    assert wpe_driver.wait_until(
        clock, lambda: STAND_IN_WORDS in b"".join(chunks),
        OTHER_EDITOR_WAIT_S, what="the other editor's words"), \
        "the wait on one session never read the other: %r" % chunks


def test_a_terminal_that_did_not_ask_is_not_read_by_a_wait(
        request, clock, tmp_path):
    """The opt-in is the driver's: a terminal started without it is read only
    while its editor ends, as before."""
    chunks = []
    slave = _stand_in_on_a_terminal(request, tmp_path, chunks.append, False)
    os.write(slave, STAND_IN_WORDS)
    assert not wpe_driver.wait_until(
        clock, lambda: bool(chunks), 1.0, what="a read nobody asked for")


def test_a_terminal_read_in_waits_needs_its_sink(request, tmp_path):
    """A source with no sink would have its bytes thrown away, so the owner
    refuses it at the start."""
    with pytest.raises(gui_owner.OwnerRefused, match="on_output"):
        _stand_in_on_a_terminal(request, tmp_path, None, True)


# @scenario SC-harness-trace-wait-D1
def test_a_number_the_row_reused_after_closing_the_terminal_is_not_read(
        request, clock, tmp_path):
    """A row that closes the editor's terminal itself, and then opens another
    descriptor that takes the same number, is not read as the editor: the
    bytes written to the other descriptor never reach the editor's driver, and
    the source is dropped.  Red when a source is read by number alone."""
    chunks = []
    master, slave = _pty_for(request)
    home = tmp_path / "home"
    home.mkdir()
    owned = gui_owner.Terminal.start(
        gui_owner.current(), shutil.which("sleep"), [STAND_IN_SECONDS],
        str(tmp_path), str(home), master, slave, label=request.node.nodeid,
        request=request, on_output=chunks.append, read_in_waits=True)
    os.close(master)
    other, writer = os.pipe()
    request.addfinalizer(lambda: _close_quietly(writer))
    if other != master:                 # else the pipe already has the number
        os.dup2(other, master)          # the number is another pipe's now
        os.close(other)
    os.write(writer, STAND_IN_WORDS)
    assert not wpe_driver.wait_until(
        clock, lambda: bool(chunks), REUSED_NUMBER_WAIT_S,
        what="bytes of a pipe that is not the editor's terminal"), \
        "the owner read another descriptor as the editor's terminal: %r" % chunks
    assert owned.drain_sources == []


# @scenario SC-harness-trace-wait-D2
def test_a_number_the_row_reused_is_not_read_by_the_drivers_own_read(request):
    """The driver's own read (WpeSession._read_for) keeps the terminal by
    number too: a row that closes the editor's terminal itself and then opens
    another descriptor that takes the number must not have it read as the
    editor.  The bytes written to the other descriptor never reach the
    session's screen, and the session says its terminal is gone.  Red when
    the driver's read selects on the number alone (the owner's waited
    sources are guarded, the row above)."""
    session, slave, _ = _session_with_a_pty(request)
    number = session.master_fd
    os.close(number)
    os.close(slave)
    other, writer = os.pipe()
    request.addfinalizer(lambda: _close_quietly(writer))
    if other != number:                 # else the pipe already has the number
        os.dup2(other, number)          # the number is another pipe's now
        os.close(other)
    os.write(writer, STAND_IN_WORDS)
    session._read_for(REUSED_NUMBER_WAIT_S, 0)
    assert STAND_IN_WORDS not in bytes(session.raw), \
        "the driver read another descriptor as the editor's terminal: %r" % bytes(session.raw)
    assert session.master_closed, \
        "the session went on believing a number it no longer owns is its terminal"


LAST_WORDS = b"t.c.ESV saved!"


class EndsAfterTheLook:
    """An editor that writes its last words and ends once the wait has looked at its terminal: where a loaded machine
    puts the end."""
    pid = 0

    def __init__(self, slave):
        self.slave = slave
        self.returncode = None
        self.looked = False

    def poll(self):
        if self.looked and self.returncode is None:
            os.write(self.slave, LAST_WORDS)
            self.returncode = 0
        return self.returncode


class MayFail:
    """What the wait tells the owner of the processes: any exit code will do."""
    def expect_exit(self):
        pass


# @scenario SC-harness-trace-wait-D3
def test_the_wait_for_the_end_reads_what_the_editor_wrote_last(monkeypatch, request):
    """The editor ends between the wait's last look at the terminal and the question whether it has ended: what it
    wrote as it left is on the screen the row reads next."""
    session, slave, _ = _session_with_a_pty(request)
    session.slave_fd = None
    session.owned = MayFail()
    session.proc = EndsAfterTheLook(slave)
    turn_over = wpe_driver._rest_of_turn

    def ends_now(what, started):
        turn_over(what, started)
        session.proc.looked = True
    monkeypatch.setattr(wpe_driver, "_rest_of_turn", ends_now)
    assert session.ended_within(REUSED_NUMBER_WAIT_S) == 0
    assert LAST_WORDS in bytes(session.raw), bytes(session.raw)


def _session_with_a_pty(request):
    """A WpeSession with a terminal and no editor behind it: what the
    session reads is the row's, so a row can say what arrives and when.
    Returns the session and the slave end; the session's input is a pipe
    the row reads back."""
    session = wpe_driver.WpeSession.__new__(wpe_driver.WpeSession)
    session._make_screen(80, 30)
    session.raw = bytearray()
    session.master_fd, slave = _pty_for(request)
    session._note_master_identity()   # as the driver's start notes it
    answers, session.input_fd = os.pipe()
    request.addfinalizer(lambda: _close_quietly(answers))
    request.addfinalizer(lambda: _close_quietly(session.input_fd))
    session.answer_server_start = True
    return session, slave, answers


# @scenario SC-harness-trace-wait-W5
def test_a_server_box_the_owner_read_is_answered_at_the_next_read(request):
    """The bytes that paint the language server's start box reach the session
    through `_take_output` (the owner's reading while a row waits); the
    session's next read, with no new output, writes the answer.  Red when
    `_read_for` looks for the box only after a chunk it read itself (M9)."""
    session, _, answers = _session_with_a_pty(request)
    session._take_output(wpe_driver.SERVER_START_HEADING.encode())
    os.set_blocking(answers, False)
    with pytest.raises(BlockingIOError):
        os.read(answers, 16)            # nothing is answered by the owner's read
    session._read_for(0.05, 0)
    assert os.read(answers, 16) == wpe_driver.SERVER_START_RUN_IT.encode()


# @scenario SC-harness-trace-wait-W6
def test_a_wait_on_a_closed_terminal_looks_once_a_turn(
        monkeypatch, request, tmp_path):
    """With the editor's terminal closed a read answers at once; the wait
    must still let its turn go by instead of looking hundreds of thousands
    of times in its length.  Red when the turn does not rest (the spin)."""
    session, slave, _ = _session_with_a_pty(request)
    os.close(slave)                     # the last writer left: reads give EIO
    real = gui_owner.trace_text
    looks = []

    def trace_text(path):
        looks.append(path)
        assert len(looks) <= LOOKS_OF_A_CLOSED_TERMINAL_CAP, \
            "%d looks in under %s s: the wait spins" % (len(looks), CLOSED_WAIT_S)
        return real(path)

    monkeypatch.setattr(gui_owner, "trace_text", trace_text)
    assert wpe_driver.wait_trace(session, tmp_path / "t", "never",
                                 CLOSED_WAIT_S) is False
    assert len(looks) >= 2


# ---- the finer grain, the sampling window and the quiet window -------------

FINEST_TURN_S = 0.05
FINEST_WINDOW_S = 1.0
FINEST_LOOKS_MIN = 15       # 20 are due in the window; the poll alone gives 10


class SteppedDriverClock:
    """The driver's time and select on a clock that only their own waits move,
    so a row counts the looks a wait takes and not the speed of the machine.
    The terminal it selects on never has anything to read."""

    def __init__(self, monkeypatch):
        self.now = 1000.0
        monkeypatch.setattr(wpe_driver, "time", self)
        monkeypatch.setattr(wpe_driver, "select", self)

    def time(self):
        return self.now

    def sleep(self, seconds):
        self.now += seconds

    def select(self, _read, _write, _error, seconds):
        self.now += seconds
        return [], [], []


# @scenario SC-harness-trace-wait-T0
def test_the_finest_turn_is_honoured_on_a_quiet_editor(
        request, monkeypatch):
    """On a terminal that writes nothing, a wait of turn_s 0.05 looks about
    twenty times a second, not ten.  Red when a read selects for the owner's
    whole poll (0.1 s) instead of what is left of the turn."""
    at_scale(monkeypatch, 1)
    session, _, _ = _session_with_a_pty(request)
    SteppedDriverClock(monkeypatch)
    looks = []
    assert wpe_driver.wait_until(
        session, lambda: looks.append(True) or False, FINEST_WINDOW_S,
        what="a quiet editor", turn_s=FINEST_TURN_S) is False
    assert len(looks) >= FINEST_LOOKS_MIN, \
        "%d looks in %s s at turn_s %s" % (
            len(looks), FINEST_WINDOW_S, FINEST_TURN_S)


FINE_TURN_S = 0.1
STATE_SHOWN_S = 0.2         # longer than one fine turn, shorter than a whole one
WINDOW_S = 1.0
QUIET_WINDOW_S = 0.3
TURN_SLACK_S = 1e-9


# @scenario SC-harness-trace-wait-T1
def test_a_wait_with_a_finer_turn_sees_a_state_a_whole_turn_steps_over(
        monkeypatch):
    """A state shown for 0.2 s is missed by looks 0.4 s apart and seen by
    looks 0.1 s apart.  Red when wait_until ignores turn_s."""
    at_scale(monkeypatch, 1)
    assert wpe_driver.TURN_S > STATE_SHOWN_S > FINE_TURN_S
    session = use_clock(monkeypatch, TransientSession(STATE_SHOWN_S))

    def shown():
        return "\n".join(session.display(drain=0)) != ""

    assert wpe_driver.wait_until(session, shown, 4, what="the brief state",
                                 turn_s=FINE_TURN_S) is True
    session = use_clock(monkeypatch, TransientSession(STATE_SHOWN_S))
    assert wpe_driver.wait_until(session, shown, 4, what="the brief state") \
        is False


# @scenario SC-harness-trace-wait-T2
def test_a_finer_turn_is_never_stretched_by_the_scale(monkeypatch, clock):
    """The ceiling is stretched and the grain is not: at a scale of 3 a wait
    of one second with a turn of 0.1 s ends within one fine turn of 3 s.
    Red when the turn is stretched with the ceiling."""
    at_scale(monkeypatch, 3)
    assert wpe_driver.wait_until(clock, lambda: False, 1.0, what="never",
                                 turn_s=FINE_TURN_S) is False
    assert 3.0 <= clock.waited < 3.0 + FINE_TURN_S + TURN_SLACK_S, clock.waited


# @scenario SC-harness-trace-wait-T3
def test_a_turn_coarser_than_the_default_or_below_the_owners_poll_is_refused(
        clock):
    """A coarser look is a weaker assertion and a faster one spins the row;
    both are refused before any read.  Red when the bounds are not checked."""
    for turn in (wpe_driver.TURN_S * 2, gui_owner.DEFAULT_POLL_S / 2, 0):
        with pytest.raises(ValueError, match="turn_s"):
            assert wpe_driver.wait_until(clock, lambda: True, 1, turn_s=turn)
        with pytest.raises(ValueError, match="turn_s"):
            wpe_driver.watch_for(clock, 1, lambda: None, turn_s=turn)
    assert clock.waited == 0


# @scenario SC-harness-trace-wait-T4
def test_a_ready_that_types_is_called_on_every_turn_until_it_is_done(
        monkeypatch, clock):
    """`ready` may act on what it finds (answer a box) and answer False until
    the last chunk is in: the wait asks again every turn and ends at once
    when it says True.  Red when the wait stops asking after the first."""
    at_scale(monkeypatch, 1)
    typed = []

    def ready():
        typed.append(clock.waited)
        return len(typed) == 5

    assert wpe_driver.wait_until(clock, ready, 10, what="five chunks typed",
                                 turn_s=FINE_TURN_S) is True
    assert len(typed) == 5


# @scenario SC-harness-trace-wait-T5
def test_a_watch_looks_every_turn_for_the_whole_window_scaled(
        monkeypatch, clock):
    """watch_for does not end when a look is satisfied: it samples for the
    whole window (stretched by the scale), calls look once a turn and checks
    the row's budget once a turn.  Red when it stops at the first look, when
    the window is not stretched, or when the budget is not checked."""
    at_scale(monkeypatch, 3)
    looks, checks = [], []
    monkeypatch.setattr(gui_owner.ROW_CLOCK, "check",
                        lambda: checks.append(clock.waited))
    result = wpe_driver.watch_for(clock, WINDOW_S, lambda: looks.append(1),
                                  turn_s=FINE_TURN_S)
    assert result is None
    assert 3.0 <= clock.waited < 3.0 + FINE_TURN_S + TURN_SLACK_S, clock.waited
    assert len(looks) == round(clock.waited / FINE_TURN_S), looks
    assert len(checks) == len(looks)


EURO_SIGN = "€"                    # three bytes in UTF-8
TEARDOWN_WORDS = b"teardown clears the screen"


# @scenario SC-harness-trace-wait-T9
def test_the_screen_feed_keeps_a_cut_character_whole_and_stops_at_the_end(
        request, tmp_path):
    """A character cut across two reads is painted whole, and what the editor
    writes while the owner ends it never reaches the screen the row reads
    afterwards.  Red when the feed decodes each chunk by itself (the cut
    character shows as replacement marks), and red when the owner does not
    stop the feed before it hands over the teardown output."""
    screen = pyte.Screen(80, 5)
    stream = pyte.Stream(screen)
    master, slave = _pty_for(request)
    home = tmp_path / "home"
    home.mkdir()
    owned = gui_owner.Terminal.start(
        gui_owner.current(), shutil.which("sleep"), [STAND_IN_SECONDS],
        str(tmp_path), str(home), master, slave, label=request.node.nodeid,
        request=request, on_output=gui_owner.screen_feeder(stream),
        read_in_waits=True)
    character = EURO_SIGN.encode("utf-8")
    os.write(slave, character[:2])
    gui_owner.read_for(QUIET_WINDOW_S, "the first two bytes of the character")
    os.write(slave, character[2:])
    gui_owner.read_for(QUIET_WINDOW_S, "the last byte of the character")
    os.write(slave, b"\r\n" + TEARDOWN_WORDS)
    owned.end_for_row()
    shown = "\n".join(screen.display)
    assert screen.display[0].rstrip() == EURO_SIGN, shown
    assert TEARDOWN_WORDS.decode() not in shown, shown


def _a_terminal_the_owner_reads(request, tmp_path, chunks):
    """A stand-in on a pty that is read while a row waits; the row writes to
    the slave end it returns, as the editor would."""
    return _stand_in_on_a_terminal(request, tmp_path, chunks.append, True)


# @scenario SC-harness-trace-wait-T6
def test_a_quiet_window_reads_the_terminal_for_its_whole_scaled_length(
        request, monkeypatch, tmp_path):
    """read_for takes in what the editor writes during the window and lasts
    the window times the scale.  Red when the window is a plain sleep."""
    at_scale(monkeypatch, 2)
    chunks = []
    slave = _a_terminal_the_owner_reads(request, tmp_path, chunks)
    os.write(slave, STAND_IN_WORDS)
    started = gui_owner.time.monotonic()
    gui_owner.read_for(QUIET_WINDOW_S, "the stand-in's words")
    lasted = gui_owner.time.monotonic() - started
    assert STAND_IN_WORDS in b"".join(chunks), chunks
    assert lasted >= QUIET_WINDOW_S * 2 - TURN_SLACK_S, lasted


# @scenario SC-harness-trace-wait-T7
def test_a_quiet_window_is_cut_into_turns_and_checks_the_budget_between(
        request, monkeypatch, tmp_path):
    """One long turn cannot be cut by the row's clock until it ends, so the
    window is passed in turns of at most TURN_READ_S, the budget checked
    before each, and the turns add up to the scaled window.  Red when the
    window is one turn."""
    at_scale(monkeypatch, 3)
    _a_terminal_the_owner_reads(request, tmp_path, [])
    turns, checks = [], []
    monkeypatch.setattr(gui_owner, "_pass_turn", turns.append)
    monkeypatch.setattr(gui_owner.ROW_CLOCK, "check",
                        lambda: checks.append(len(turns)))
    gui_owner.read_for(WINDOW_S, "a long window")
    assert max(turns) <= gui_owner.TURN_READ_S + TURN_SLACK_S, turns
    assert sum(turns) == pytest.approx(3.0)
    assert checks == list(range(len(turns))), checks


# @scenario SC-harness-trace-wait-T8
def test_a_quiet_window_is_refused_when_no_terminal_asked_to_be_read(
        request, tmp_path):
    """With no process read in waits the window would be a plain sleep that
    reads nothing; the owner refuses it.  Red when the refusal is removed."""
    _stand_in_on_a_terminal(request, tmp_path, lambda data: None, False)
    with pytest.raises(gui_owner.OwnerRefused, match="read_in_waits"):
        gui_owner.read_for(QUIET_WINDOW_S, "a window that reads nothing")


# ---- the oracle's quiet read, the closed terminal's rest, the second terminal
# and the oracle's budget ------------------------------------------------------

QUIET_MINIMUM_S = 0.3
QUIET_STEP_S = 0.1
QUIET_LIMIT_OF_THE_ROW_S = 1.0
BUSY_WINDOWS = 3                    # windows the stand-in writer keeps writing in
NEVER_QUIET_SCALE = 3
WINDOWS_TO_PASS_THE_SCALED_LIMIT = 4    # ceil(1.0 * 3 / (0.3 * 3))
DUMP_STAND_IN_BYTES = b"bytes on the dump pipe"
SLOW_FEED_S = 0.02
CLOSED_TURN_S = 0.1
CLOSED_WINDOW_S = 1.0
CLOSED_TURNS_MIN, CLOSED_TURNS_MAX = 9, 11
FLOOD_FILLS = 3                     # how often the flood fills a pty
FLOOD_WINDOW_S = 1.0
FLOOD_TURN_S = 0.1
FLOOD_WRITE_CHUNK = 4096
FLOOD_JOIN_S = 5
BUDGET_WAIT_S = 5
BUDGET_CUT_WITHIN_S = 2.0


def _bare_edit_session(request):
    """An EditSession with a terminal and a dump pipe and no editor behind
    them: what it reads is the row's.  Returns the session and the two
    write ends (the pty's slave and the pipe's)."""
    stand = oracle.EditSession.__new__(oracle.EditSession)
    stand._make_screen(80, 30)
    stand.reader = oracle.DumpReader()
    stand.fed_bytes = 0
    stand.master_fd, slave = _pty_for(request)
    stand.dump_fd, dump_w = os.pipe()
    request.addfinalizer(lambda: _close_quietly(stand.dump_fd))
    request.addfinalizer(lambda: _close_quietly(dump_w))
    return stand, slave, dump_w


def _edit_session_read_in_waits(request, tmp_path):
    """A bare EditSession whose terminal and dump pipe the owner reads
    through the session's own sinks, as the real session starts them."""
    stand, slave, dump_w = _bare_edit_session(request)
    home = tmp_path / "home"
    home.mkdir()
    gui_owner.Terminal.start(
        gui_owner.current(), shutil.which("sleep"), [STAND_IN_SECONDS],
        str(tmp_path), str(home), stand.master_fd, slave,
        label=request.node.nodeid, request=request,
        on_output=stand._feed_screen,
        extra_drains=((stand.dump_fd, stand._feed_dump),),
        read_in_waits=True)
    return stand, slave, dump_w


def _scripted_read_for(monkeypatch, stand, feeds):
    """Replace the owner's window by a script: each call records its seconds
    and, when @feeds says so for that call's number, hands the session a
    byte as the editor would.  Returns the list of the seconds asked."""
    asked = []

    def read_for(seconds, what):
        asked.append(seconds)
        if feeds(len(asked)):
            stand._feed_screen(b"x")

    monkeypatch.setattr(gui_owner, "read_for", read_for)
    return asked


# @scenario SC-harness-trace-wait-Q1
def test_a_quiet_read_lasts_its_minimum_times_the_scale_even_when_quiet(
        request, monkeypatch, tmp_path):
    """An editor that writes nothing still gets the minimum window, stretched
    by the scale, before the read may end.  Red when the minimum is dropped."""
    at_scale(monkeypatch, 2)
    stand, _, _ = _edit_session_read_in_waits(request, tmp_path)
    started = gui_owner.time.monotonic()
    stand.read_quiet(QUIET_MINIMUM_S, QUIET_STEP_S)
    lasted = gui_owner.time.monotonic() - started
    assert lasted >= QUIET_MINIMUM_S * 2 - TURN_SLACK_S, lasted


# @scenario SC-harness-trace-wait-Q2
def test_a_quiet_read_goes_on_while_bytes_arrive_and_ends_one_window_after(
        request, monkeypatch, tmp_path):
    """The minimum window, then one quiet window per stretch in which bytes
    kept arriving, and one more that is quiet: a writer that stops after N
    windows ends the read at window N + 1.  Red when the read returns after
    the first window."""
    at_scale(monkeypatch, 1)
    stand, _, _ = _edit_session_read_in_waits(request, tmp_path)
    first_quiet_call = 2
    asked = _scripted_read_for(
        monkeypatch, stand,
        lambda n: first_quiet_call <= n < first_quiet_call + BUSY_WINDOWS)
    stand.read_quiet(QUIET_MINIMUM_S, QUIET_STEP_S)
    assert asked == [QUIET_MINIMUM_S] + [QUIET_STEP_S] * (BUSY_WINDOWS + 1), asked


# @scenario SC-harness-trace-wait-Q3
def test_an_editor_that_never_goes_quiet_ends_the_read_at_the_scaled_limit(
        request, monkeypatch, tmp_path):
    """A writer that never stops ends the read with ChannelTimeout once the
    windows read add up to the limit stretched by the scale, not before and
    not long after.  Red when the limit is not stretched."""
    at_scale(monkeypatch, NEVER_QUIET_SCALE)
    monkeypatch.setattr(oracle, "QUIET_LIMIT_S", QUIET_LIMIT_OF_THE_ROW_S)
    stand, _, _ = _edit_session_read_in_waits(request, tmp_path)
    asked = _scripted_read_for(monkeypatch, stand, lambda n: n > 1)
    with pytest.raises(oracle.ChannelTimeout, match="not quiet"):
        stand.read_quiet(QUIET_MINIMUM_S, QUIET_MINIMUM_S)
    assert len(asked) == 1 + WINDOWS_TO_PASS_THE_SCALED_LIMIT, asked


# @scenario SC-harness-trace-wait-Q4
def test_bytes_on_the_dump_pipe_count_as_the_editor_not_being_quiet(
        request, monkeypatch, tmp_path):
    """What the editor writes to the dump pipe is read through the session's
    own sink and counted, so a window in which only the pipe is written is a
    busy one.  Red when the sink does not count."""
    at_scale(monkeypatch, 1)
    stand, _, dump_w = _edit_session_read_in_waits(request, tmp_path)
    os.write(dump_w, DUMP_STAND_IN_BYTES)
    gui_owner.read_for(QUIET_STEP_S, "the dump stand-in's bytes")
    assert stand.fed_bytes == len(DUMP_STAND_IN_BYTES), stand.fed_bytes
    assert stand.reader.pending == DUMP_STAND_IN_BYTES


# @scenario SC-harness-trace-wait-Q5
def test_the_oracles_own_waits_count_what_they_read_from_the_dump_pipe(
        request):
    """_wait_for and _pump take the dump pipe through the same sink, so a
    byte read there is counted too.  Red when either feeds the reader
    directly."""
    stand, _, dump_w = _bare_edit_session(request)
    os.write(dump_w, DUMP_STAND_IN_BYTES)
    stand._pump([stand.dump_fd], QUIET_STEP_S, {"pty": 0, "dump": 0})
    assert stand.fed_bytes == len(DUMP_STAND_IN_BYTES), stand.fed_bytes
    os.write(dump_w, DUMP_STAND_IN_BYTES)
    with pytest.raises(oracle.ChannelTimeout):
        stand._wait_for(1, QUIET_STEP_S)
    assert stand.fed_bytes == 2 * len(DUMP_STAND_IN_BYTES), stand.fed_bytes


class ClosedTerminalSession:
    """A session whose terminal is closed: a read answers at once, as the
    real one does after the editor ended."""
    master_closed = True

    def _read_for(self, seconds, settle=0.0):
        return None


# @scenario SC-harness-trace-wait-R6
def test_a_turn_of_a_closed_terminal_rests_for_the_turn_asked(monkeypatch):
    """A finer turn than TURN_S is rested for as asked: in CLOSED_WINDOW_S
    the wait looks about CLOSED_WINDOW_S / CLOSED_TURN_S times, not
    CLOSED_WINDOW_S / TURN_S.  Red when the rest is TURN_S."""
    at_scale(monkeypatch, 1)
    SteppedDriverClock(monkeypatch)
    looks = []

    def ready():
        looks.append(len(looks))
        return False

    assert wpe_driver.wait_until(ClosedTerminalSession(), ready,
                                 CLOSED_WINDOW_S, what="a closed terminal",
                                 turn_s=CLOSED_TURN_S) is False
    assert CLOSED_TURNS_MIN <= len(looks) <= CLOSED_TURNS_MAX, looks


class RealTimeSession:
    """A session that lets each turn go by without reading anything, so
    only the owner's own reading of the other terminals takes bytes."""
    master_closed = False

    def _read_for(self, seconds, settle=0.0):
        gui_owner.time.sleep(seconds)


def _what_a_pty_holds(request):
    """The bytes a terminal nobody reads takes before a write would wait: a
    few KB or many, by the system."""
    _master, slave = _pty_for(request)
    os.set_blocking(slave, False)
    held = 0
    try:
        while True:
            held += os.write(slave, b"x" * FLOOD_WRITE_CHUNK)
    except BlockingIOError:
        return held


def _flood_the_slave(slave, flood, written):
    """Write @flood bytes to @slave in chunks, as an editor that paints a lot
    would; a write that fails because the terminal closed ends it.
    @written receives the count at the end."""
    sent = 0
    try:
        while sent < flood:
            sent += os.write(slave, b"x" * min(FLOOD_WRITE_CHUNK, flood - sent))
    except OSError:
        pass
    written.append(sent)


# @scenario SC-harness-trace-wait-R7
def test_a_watch_takes_what_a_second_editor_writes_beyond_what_a_pty_holds(
        request, monkeypatch, tmp_path):
    """While a row watches one session, a second editor that writes more
    than its terminal holds is read, so it is not left blocked in its write.
    Red when watch_for does not read the owner's other terminals."""
    at_scale(monkeypatch, 1)
    chunks, written = [], []
    holds = _what_a_pty_holds(request)
    flood = FLOOD_FILLS * holds
    slave = _stand_in_on_a_terminal(request, tmp_path, chunks.append, True)
    writer = threading.Thread(target=_flood_the_slave, args=(slave, flood, written),
                              daemon=True)
    writer.start()
    wpe_driver.watch_for(RealTimeSession(), FLOOD_WINDOW_S, lambda: None,
                         turn_s=FLOOD_TURN_S)
    writer.join(FLOOD_JOIN_S)
    assert not writer.is_alive(), \
        "the second editor stayed blocked in its write: %d bytes taken, a pty holds %d" \
        % (sum(len(c) for c in chunks), holds)
    assert sum(len(c) for c in chunks) == written[0] == flood


# @scenario SC-harness-trace-wait-R10
def test_the_oracles_wait_for_an_answer_ends_when_the_rows_budget_runs_out(
        request, monkeypatch):
    """With the row's budget spent, the oracle's wait for a dump ends at its
    next turn with RowOverBudget naming what it waited for, not after its own
    timeout.  Red when _wait_for does not check the row's clock."""
    at_scale(monkeypatch, 1)
    stand, _, _ = _bare_edit_session(request)
    monkeypatch.setattr(gui_owner.ROW_CLOCK, "pending", True)
    started = gui_owner.time.monotonic()
    with pytest.raises(gui_owner.RowOverBudget, match="answer to key 1"):
        stand._wait_for(1, BUDGET_WAIT_S)
    assert gui_owner.time.monotonic() - started < BUDGET_CUT_WITHIN_S


SAVE_STAND_IN_DELAY_S = 1.0      # how long after the key the stand-in writes
SAVE_STAND_IN_TEXT = "saved text\n"
SAVE_STAND_IN_STALE = "old text\n"


class SaveStandIn:
    """A session whose save key makes the file change later, by a timer of
    its own (nothing of the editor): the write the owner has to wait for.

    @hold_open: the file is cut at once and kept open (this process is the
    "editor") until the delay has passed, as the editor's in-place write
    does, so a changed identity alone is a save half done."""
    master_closed = False
    saved_text = wpe_driver.WpeSession.saved_text
    _await_rewrite = wpe_driver.WpeSession._await_rewrite
    _file_identity = wpe_driver.WpeSession._file_identity
    _save_is_done = wpe_driver.WpeSession._save_is_done
    _read_file = staticmethod(wpe_driver.WpeSession._read_file)

    def __init__(self, path, hold_open=False):
        self.path = str(path)
        self.hold_open = hold_open
        self.proc = type("Proc", (), {"pid": os.getpid()})()
        self.timers = []

    def _read_for(self, seconds, settle=0.0):
        gui_owner.time.sleep(seconds)

    def key(self, *keys, delay=0.0):
        """The save key: the file changes SAVE_STAND_IN_DELAY_S later."""
        if self.hold_open:
            fh = open(self.path, "w")
            timer = threading.Timer(SAVE_STAND_IN_DELAY_S, self._finish, (fh,))
        else:
            timer = threading.Timer(SAVE_STAND_IN_DELAY_S, self._rewrite)
        timer.start()
        self.timers.append(timer)

    def _rewrite(self):
        with open(self.path, "w") as fh:
            fh.write(SAVE_STAND_IN_TEXT)

    def _finish(self, fh):
        fh.write(SAVE_STAND_IN_TEXT)
        fh.close()


def _stand_in_with_a_file(tmp_path, hold_open=False):
    """A SaveStandIn on a file that holds the stale text."""
    path = tmp_path / "t.c"
    path.write_text(SAVE_STAND_IN_STALE)
    return SaveStandIn(path, hold_open=hold_open)


# @scenario SC-harness-trace-wait-R11
def test_the_save_owner_waits_for_a_write_that_lands_later(
        monkeypatch, tmp_path):
    """A save that lands SAVE_STAND_IN_DELAY_S after the key is read after it
    landed: the owner returns the new text.  Red (the stale text comes back)
    when _await_rewrite returns at once, see the next row."""
    at_scale(monkeypatch, 1)
    stand = _stand_in_with_a_file(tmp_path)
    try:
        assert stand.saved_text() == SAVE_STAND_IN_TEXT
    finally:
        for timer in stand.timers:
            timer.join()


# @scenario SC-harness-trace-wait-R11
def test_the_save_owner_is_red_when_it_does_not_wait(monkeypatch, tmp_path):
    """The mutation of the row above: with _await_rewrite returning at once
    the owner hands back the text from before the save.  This is what a row
    that read the file after a fixed pause saw on a loaded host."""
    at_scale(monkeypatch, 1)
    monkeypatch.setattr(SaveStandIn, "_await_rewrite",
                        lambda self, before, path=None: None)
    stand = _stand_in_with_a_file(tmp_path)
    try:
        assert stand.saved_text() == SAVE_STAND_IN_STALE
    finally:
        for timer in stand.timers:
            timer.join()


# @scenario SC-harness-trace-wait-R11
def test_the_save_owner_does_not_read_a_half_written_file(
        monkeypatch, tmp_path):
    """The editor cuts the file and writes it through one descriptor, so the
    file changes (empty) well before the text is in it.  The owner waits for
    the editor to let go: it returns the whole text, not the empty file."""
    at_scale(monkeypatch, 1)
    stand = _stand_in_with_a_file(tmp_path, hold_open=True)
    try:
        assert stand.saved_text() == SAVE_STAND_IN_TEXT
    finally:
        for timer in stand.timers:
            timer.join()


# @scenario SC-harness-trace-wait-R11
def test_the_save_owner_is_red_when_the_identity_alone_decides(
        monkeypatch, tmp_path):
    """The mutation of the row above: a predicate that looks at the identity
    only sees the cut file and the owner reads it empty."""
    at_scale(monkeypatch, 1)
    monkeypatch.setattr(
        SaveStandIn, "_save_is_done",
        lambda self, before, path: self._file_identity(path) != before)
    stand = _stand_in_with_a_file(tmp_path, hold_open=True)
    try:
        assert stand.saved_text() == ""
    finally:
        for timer in stand.timers:
            timer.join()


# @scenario SC-harness-wait-start-lines-hard
def test_a_start_line_has_no_allowance_in_the_wait_check():
    """Rule WG reached zero: an allow line for it is itself refused, and every
    site of it is named by the rules the check always applies (it is not one
    of the swept rules, whose sites an allow line may count)."""
    import check_test_waits
    rule = check_test_waits.RULE_START_LINE
    key = ("tests/x.py", rule)
    said = check_test_waits.over_the_allowance({key: [3]}, {key: 1})
    assert said and "no allowance" in said[0], said
    assert rule in check_test_waits.HARD_RULES
    assert rule in check_test_waits.RULES
    assert rule not in check_test_waits.SWEPT_RULES


# @scenario SC-harness-wait-hold-for
def test_a_hold_lasts_its_seconds_times_the_scale_in_turns_the_budget_can_cut(monkeypatch):
    """The one sleep a row may make is the owner's: stretched by the scale
    and cut into turns, between which the row's clock is checked."""
    monkeypatch.setenv(gui_owner.WAIT_SCALE_VAR, "2")
    turns, checks = [], []
    monkeypatch.setattr(gui_owner, "_pass_turn", turns.append)
    monkeypatch.setattr(gui_owner.ROW_CLOCK, "check", lambda: checks.append(1))
    gui_owner.hold_for(1.5, "a process held stopped")
    assert abs(sum(turns) - 3.0) < 1e-9, turns
    assert max(turns) <= gui_owner.TURN_READ_S, turns
    assert len(checks) == len(turns) and turns, (turns, checks)


# @scenario SC-rows-observe-c5-1
def test_a_save_that_never_rewrites_the_file_is_named_at_its_deadline(tmp_path):
    """The graphical drivers' save waits for the file to be rewritten: a file
    that stays what it was ends in a named timeout and does not return."""
    path = tmp_path / "t.c"
    path.write_text("one\n")
    before = wpe_driver.file_identity(str(path))
    with pytest.raises(gui_owner.OwnerTimeout) as raised:
        wpe_driver.await_rewrite_gui(os.getpid(), before, str(path), 0.3,
                                     lambda: "still the file from before")
    assert "rewrite" in str(raised.value) and "still the file" in str(raised.value)


# @scenario SC-rows-observe-c5-2
def test_a_save_whose_file_changed_but_is_still_held_open_has_not_landed(tmp_path):
    """The file's identity moved while the editor still holds it open for its
    write: the mtime alone let this through, the owner's signal does not."""
    path = tmp_path / "t.c"
    path.write_text("one\n")
    before = wpe_driver.file_identity(str(path))
    with open(str(path), "w") as holding:
        holding.write("two two\n")
        holding.flush()
        with pytest.raises(gui_owner.OwnerTimeout):
            wpe_driver.await_rewrite_gui(os.getpid(), before, str(path), 0.3,
                                         lambda: "still held open")


@needs("lsof")
def test_a_held_file_is_seen_where_there_is_no_proc(monkeypatch, tmp_path):
    """A system without /proc (macOS) is asked with lsof: a file still held
    open for its write is seen as held, and as let go once it is closed."""
    monkeypatch.setattr(procinfo, "has_procfs", lambda: False)
    path = tmp_path / "t.c"
    with open(str(path), "w"):
        assert wpe_driver.editor_holds_open(os.getpid(), str(path))
    assert not wpe_driver.editor_holds_open(os.getpid(), str(path))


def test_an_lsof_that_says_nothing_has_not_said_that_the_file_is_closed(monkeypatch, tmp_path):
    """Without /proc, an lsof that printed no line about a living editor: the
    save has not landed, or the row reads a file that is cut and not written yet."""
    monkeypatch.setattr(procinfo, "has_procfs", lambda: False)
    monkeypatch.setattr(procinfo, "_tool_output", lambda argv: "")
    monkeypatch.setattr(procinfo, "run_state", lambda pid: "S")
    path = tmp_path / "t.c"
    path.write_text("one\n")
    before = wpe_driver.file_identity(str(path))
    path.write_text("")
    assert not wpe_driver.save_is_done(os.getpid(), before, str(path))
    monkeypatch.setattr(procinfo, "run_state", lambda pid: procinfo.GONE)
    assert wpe_driver.save_is_done(os.getpid(), before, str(path)), "an editor that ended holds nothing"


@pytest.mark.parametrize("installed,held", [("/usr/sbin/lsof", True), (None, False)])
def test_an_lsof_that_hangs_is_not_one_that_is_not_installed(monkeypatch, tmp_path, installed, held):
    """Without /proc: a hung lsof has not said that the file is closed, and the wait looks again; where
    there is none the file's identity alone is the signal."""
    monkeypatch.setattr(procinfo, "has_procfs", lambda: False)
    monkeypatch.setattr(procinfo, "_tool_output", lambda argv: None)
    monkeypatch.setattr(procinfo.shutil, "which", lambda name: installed)
    assert wpe_driver.editor_holds_open(os.getpid(), str(tmp_path / "t.c")) is held


# @scenario SC-rows-observe-c5-3
def test_a_save_that_landed_returns_at_once(tmp_path):
    path = tmp_path / "t.c"
    path.write_text("one\n")
    before = wpe_driver.file_identity(str(path))
    path.write_text("two two\n")
    wpe_driver.await_rewrite_gui(os.getpid(), before, str(path), 1, lambda: "")
