"""An Edit on a file whose lines are wider than Max. Columns sends whole lines.

The editor folds a line wider than Max. Columns over several rows.  The window
an Edit sends when the file is over the context cap (AI_CTX_MAX, 16000 bytes),
and the block it sends when text is marked, are made of lines: the window
begins at the first row of a line and ends at the last row of a line, counted
against the cap by whole lines, and a mark that falls inside a wrapped line
takes that line whole.  Otherwise the model is given half a line as if it were
a line, its reply (whole lines) goes over the half, and the file is left with a
line cut or doubled.

The seed is 100 lines of 250 bytes (25100 bytes, over the cap) with Max.
Columns 40, so a line is seven rows.  The mock answers the way a model does
for the lines the editor should send; the bytes on disk after the reply is
accepted and the file saved are then the seed with one line changed.
"""
import os

import pytest
from build_config import requires
from wpe_driver import WpeSession, ALT, wait_screen, wait_trace, wait_until

AI_CTX_MAX = 16000
LINE_BYTES = 250
LINES = [("L%03d " % i) + chr(ord("a") + i % 26) * (LINE_BYTES - 5) for i in range(100)]
BIG = "".join(l + "\n" for l in LINES)
RC = "[General]\nMaxColumn : 40\n"
CTRL_END = "\033[1;5F"
CTRL_HOME = "\033[1;5H"
CTRL_K = "\x0b"
PGDN = "\033[6~"
PAGES_MAX = 10

pytestmark = requires("enable-ai")


def _env(tmp_path, reply):
    return {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock",
            "XWPE_AI_MOCK_REPLY": reply, "XWPE_AI_TRACE": str(tmp_path / "e.trace")}


def _session(tmp_path, text, reply):
    config = tmp_path / ".config" / "xwpe"
    config.mkdir(parents=True)
    (config / "xwperc").write_text(RC)
    return WpeSession(str(tmp_path), text, env_extra=_env(tmp_path, reply), wait=1.5)


def _lines_that_fit(lines, first, last_allowed=None):
    """The lines of the window around @first the way the editor must pick them:
    whole lines, grown downwards then upwards while the next line still fits."""
    lo = hi = first
    used = len(lines[first]) + 1
    grew = True
    while grew:
        grew = False
        if hi < len(lines) - 1 and used + len(lines[hi + 1]) + 1 <= AI_CTX_MAX:
            hi += 1
            used += len(lines[hi]) + 1
            grew = True
        if lo > 0 and used + len(lines[lo - 1]) + 1 <= AI_CTX_MAX:
            lo -= 1
            used += len(lines[lo]) + 1
            grew = True
    return lo, hi


def _goto_line(s, n):
    """Search > Go to Line: the cursor on line @n of the file (not row n)."""
    s.key(ALT.SEARCH, delay=0.4)
    s.key("g", delay=0.6)
    s.key(str(n))
    s.key("\r", delay=0.6)


def _read(path):
    with open(path, encoding="utf-8") as fh:
        return fh.read()


def _edit_and_accept(s, want, instr="change it"):
    """Ask for the edit, accept the proposal, save, and return the file on disk
    (waited for until it holds @want, so a wrong text is read as it stands)."""
    s.key(ALT.AI)
    s.key("e")
    s._drain(0.5)
    s.key(instr)
    s.key("\r", delay=0.8)
    assert wait_screen(s, "Proposed change"), "no diff overlay:\n" + "\n".join(s.display())
    for _ in range(PAGES_MAX):                              # the box takes y once its last row was shown
        s.key(PGDN, delay=0.3)
    s.key("y", delay=0.8)
    trace = os.path.join(os.path.dirname(s.path), "e.trace")
    assert wait_trace(s, trace, "edit applied"), _read(trace)
    s.key("\033OQ", delay=0.3)                              # F2: save
    wait_until(s, lambda: _read(s.path) == want, 12, what="the file to hold the edited text")
    return _read(s.path)


def _expected(lo, hi, which):
    edited = LINES[lo:hi + 1]
    edited[which - lo] = "EDITED " + edited[which - lo][7:]
    reply = "".join(l + "\n" for l in edited)
    want = LINES[:lo] + edited + LINES[hi + 1:]
    return reply, "".join(l + "\n" for l in want)


# @scenario SC-ai-edit-67
def test_the_window_from_the_top_ends_at_the_end_of_a_line(tmp_path):
    """The cursor at the top of a file over the cap: the window grows down by
    whole lines, so it ends where a line ends and the reply goes over lines."""
    lo, hi = _lines_that_fit(LINES, 0)
    assert lo == 0 and hi < len(LINES) - 1
    reply, want = _expected(lo, hi, 10)
    with _session(tmp_path, BIG, reply) as s:
        out = _edit_and_accept(s, want)
        assert s.alive()
    assert out == want, "the file on disk is not the seed with line 11 changed"


# @scenario SC-ai-edit-67
def test_the_window_from_the_bottom_begins_at_the_start_of_a_line(tmp_path):
    """The cursor at the end of the file: the window grows up by whole lines,
    so it begins where a line begins."""
    lo, hi = _lines_that_fit(LINES, len(LINES) - 1)
    assert hi == len(LINES) - 1 and lo > 0
    reply, want = _expected(lo, hi, hi - 5)
    with _session(tmp_path, BIG, reply) as s:
        _goto_line(s, len(LINES))
        out = _edit_and_accept(s, want)
        assert s.alive()
    assert out == want, "the file on disk is not the seed with one line changed"


# @scenario SC-ai-edit-67
def test_the_window_over_a_last_line_with_no_break_keeps_it_whole(tmp_path):
    """The file's last line has no line break: the window that ends there takes
    it whole, and after the reply is accepted the line is neither cut nor
    doubled (whether the editor then adds the final break is its option's)."""
    text = BIG[:-1]
    lo, hi = _lines_that_fit(LINES, len(LINES) - 1)
    reply, want = _expected(lo, hi, hi - 5)
    want = want[:-1]
    with _session(tmp_path, text, reply) as s:
        _goto_line(s, len(LINES))
        out = _edit_and_accept(s, want)
        assert s.alive()
    assert out.rstrip("\n") == want.rstrip("\n"), "the last line was cut or doubled"


# @scenario SC-ai-edit-68
def test_a_mark_inside_a_wrapped_line_takes_that_line_whole(tmp_path):
    """Text marked from the middle of one wrapped line to the middle of the next
    but one is a block of those three lines, whole: the reply for three lines
    goes over three lines."""
    reply, want = _expected(0, 2, 1)
    with _session(tmp_path, BIG, reply) as s:
        s.key("\033[B" * 2, delay=0.2)                  # row 2 of line 1
        s.key(CTRL_K, "b", delay=0.2)
        s.key("\033[B" * 20, delay=0.2)                 # row 6 of line 3, in the middle of it
        s.key(CTRL_K, "k", delay=0.2)
        out = _edit_and_accept(s, want)
        assert s.alive()
    assert out == want, "the block was not taken as whole lines"


# @scenario SC-ai-edit-70
def test_the_pane_names_the_lines_of_the_file_not_the_rows_of_the_screen(tmp_path):
    """A window of a file over the cap: the pane says which lines were sent, as
    the file counts them (a line of eight rows is one line), the way Go to Line
    and the frame do."""
    lo, hi = _lines_that_fit(LINES, 0)
    reply, want = _expected(lo, hi, 10)
    sent = "lines %d-%d of %d sent" % (lo + 1, hi + 1, len(LINES))
    with _session(tmp_path, BIG, reply) as s:
        s.key(ALT.AI)
        s.key("e")
        s._drain(0.5)
        s.key("change it")
        s.key("\r", delay=0.8)
        assert wait_screen(s, sent), "the pane does not say %r:\n%s" % (sent, "\n".join(s.display()))
        assert s.alive()


ONE_LINE_BYTES = 60000          # one line, many times the cap
TOO_LONG_WORDS = "nothing was sent"


def _nothing_is_sent(tmp_path, s, trace_name="e.trace"):
    """The pane says nothing was sent, no prompt is open, and no request was made."""
    assert wait_screen(s, TOO_LONG_WORDS), "the pane did not say why:\n" + "\n".join(s.display())
    shown = "\n".join(s.display())
    assert "AI edit instruction" not in shown, "the prompt opened for an Edit that sends nothing:\n" + shown
    trace = tmp_path / trace_name
    text = trace.read_text() if trace.exists() else ""
    assert "mock request" not in text and "edit stream" not in text, text


# @scenario SC-ai-edit-69
def test_one_line_over_the_cap_is_never_sent_whole(tmp_path):
    """A file of one minified line, many times the cap, nothing marked: nothing
    is sent (the model is not given the whole line, nor a cut of it) and the pane
    says why in words."""
    text = "x" * ONE_LINE_BYTES + "\n"
    with _session(tmp_path, text, "unused") as s:
        s.key(ALT.AI)
        s.key("e", delay=0.8)
        _nothing_is_sent(tmp_path, s)
        assert s.alive()


# @scenario SC-ai-edit-69
def test_a_mark_inside_a_line_over_the_cap_sends_nothing_either(tmp_path):
    """A mark smaller than the cap inside a line over the cap is widened to its
    line, and the line is too long: the same words, nothing sent."""
    text = "x" * ONE_LINE_BYTES + "\n"
    with _session(tmp_path, text, "unused") as s:
        s.key(CTRL_K, "b", delay=0.2)
        s.key("\033[B" * 3, delay=0.2)
        s.key(CTRL_K, "k", delay=0.2)
        s.key(ALT.AI)
        s.key("e", delay=0.8)
        _nothing_is_sent(tmp_path, s)
        assert s.alive()


# @scenario SC-ai-edit-69
def test_the_cursor_on_a_line_over_the_cap_among_short_lines_sends_nothing(tmp_path):
    """Short lines and one over the cap, the cursor on it: nothing is sent."""
    text = "int a;\n" * 3 + "y" * ONE_LINE_BYTES + "\n" + "int b;\n" * 3
    with _session(tmp_path, text, "unused") as s:
        _goto_line(s, 4)
        s.key(ALT.AI)
        s.key("e", delay=0.8)
        _nothing_is_sent(tmp_path, s)
        assert s.alive()
