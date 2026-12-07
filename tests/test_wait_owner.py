"""The owner's APIs for durations (tests/gui_owner.py): what a row hands the
product, how a measured time is bounded, how a file time is made."""
import os
import pty
import shutil

import pytest

import gui_owner
import wpe_driver
from test_wait_scale import clock  # noqa: F401  (the fixture the rows use)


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


def _session_with_a_pty(request):
    """A WpeSession with a terminal and no editor behind it: what the
    session reads is the row's, so a row can say what arrives and when.
    Returns the session and the slave end; the session's input is a pipe
    the row reads back."""
    session = wpe_driver.WpeSession.__new__(wpe_driver.WpeSession)
    session.screen = wpe_driver.SafeScreen(80, 30)
    session.stream = wpe_driver._RepStream(session.screen)
    session.raw = bytearray()
    session.master_fd, slave = _pty_for(request)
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
