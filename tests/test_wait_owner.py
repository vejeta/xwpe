"""The owner's APIs for durations (tests/gui_owner.py): what a row hands the
product, how a measured time is bounded, how a file time is made."""
import os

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
