"""A mouse button held down does not stop the editor serving its loop (terminal).

Every wait for the pointer while a button is held is the one owner's
(we_hold.c): a sleep in the editor's own fd loop.  So the request to end the
editor (SIGTERM, SIGHUP), a build that ended and every other stream is served
while the button is down, the editor never turns without sleeping, and a key
typed during the hold is read after it, once.

The hold is a raw SGR press with no release, the way a terminal reports a
button still down.  The rows read the editor's own process: its exit status,
its CPU time and the bytes it wrote on its way out.

Not reachable headless, said once here: the bare Linux console with GPM (the
console mouse's wait, WpeGpmHoldWait, and the keyboard muted for the length of
a hold).  The manual line is in WAYLAND-TESTING.txt: hold a button in the
text on a bare console, `kill` the editor from another console and find the
.ESV file written; type a key while the button is down and see no CPU load
and the key typed after the release.
"""
import os
import signal

from hold_rows import CPU_BOUND, CPU_WINDOW_S, cpu_fraction as _cpu_fraction
import program_gate
from wpe_driver import WpeSession, ALT, wait_screen, wait_until

F9 = "\033[20~"                   # Make: compile and link
ENDED_MARK = "BUILDENDEDMARK"     # the stand-in compiler's one line
DEFERRED_TRACE = "paint deferred the build's end"
TRACK_ROW_BUILD = 5               # 1-based: on the text window's track above Messages
COLS = 80
ROWS = 30
LINES = 120
SEED = "".join("line %03d of the text\n" % i for i in range(LINES))
TRACK_COL, TRACK_ROW = 80, 12     # 1-based: on the vertical track of the text window
TEXT_COL, TEXT_ROW = 10, 6        # 1-based: in the text
DIALOG_BOX_COL, DIALOG_BOX_ROW = 20, 5   # 1-based: the "Show Endmark" box of Editor-Options
MOUSE_OFF = b"\x1b[?1000l"        # the reports off: written as the editor leaves
END_BOUND_S = 3.0                 # the editor must be gone within this of the signal
CPU_BOUND_AFTER_ESC = 0.50        # the lockup used 0.99
TYPED = "qzxkept"


def _sgr(button, col, row, press=True):
    """An SGR 1006 mouse report at 1-based screen (col, row)."""
    return "\x1b[<%d;%d;%d%s" % (button, col, row, "M" if press else "m")


def _read_text(path):
    """What the file holds now, "" before it exists."""
    try:
        with open(str(path), errors="replace") as fh:
            return fh.read()
    except OSError:
        return ""


def _hold_the_track(w):
    """Press on the vertical track and keep the button down."""
    w.key(_sgr(0, TRACK_COL, TRACK_ROW), delay=0.6)


def _ended_by(w, sig):
    """Wait for the editor to end after @sig was sent; return its status."""
    w.ended_within(END_BOUND_S, "the editor to end by %s with a button held" % sig.name)
    return w.proc.poll()


# @scenario SC-hold-end-1
def test_sigterm_with_a_track_click_held_ends_the_editor(tmp_path):
    """Button down on the scrollbar track, SIGTERM: the editor ends within a
    moment, by the signal, and writes the mouse reports off on its way out."""
    with WpeSession(str(tmp_path), SEED) as w:
        _hold_the_track(w)
        written = len(w.raw)
        os.kill(w.proc.pid, signal.SIGTERM)
        status = _ended_by(w, signal.SIGTERM)
        assert status == -signal.SIGTERM, "the editor ended with status %r" % status
        w._drain(0.5)
        assert MOUSE_OFF in bytes(w.raw[written:]), \
            "the mouse reports were not switched off on the way out"


# @scenario SC-hold-end-2
def test_sighup_with_a_track_click_held_ends_the_editor(tmp_path):
    """The same with SIGHUP (the terminal went away)."""
    with WpeSession(str(tmp_path), SEED) as w:
        _hold_the_track(w)
        os.kill(w.proc.pid, signal.SIGHUP)
        status = _ended_by(w, signal.SIGHUP)
        assert status == -signal.SIGHUP, "the editor ended with status %r" % status


# @scenario SC-hold-end-3
def test_the_text_typed_before_a_held_click_is_saved_when_the_editor_ends(tmp_path):
    """Text typed and not saved, then a button held and SIGTERM: the
    recovery file holds the text."""
    with WpeSession(str(tmp_path), SEED) as w:
        w.key(TYPED, delay=0.5)
        _hold_the_track(w)
        os.kill(w.proc.pid, signal.SIGTERM)
        _ended_by(w, signal.SIGTERM)
    saved = [p for p in os.listdir(str(tmp_path)) if p.endswith(".ESV")]
    assert saved, "no recovery file in %r" % os.listdir(str(tmp_path))
    with open(os.path.join(str(tmp_path), saved[0]), errors="replace") as fh:
        assert TYPED in fh.read(), "the recovery file lacks the typed text"


# @scenario SC-hold-end-4
def test_a_held_button_with_nothing_to_do_uses_no_cpu(tmp_path):
    """Three seconds with the button down and no motion: the editor sleeps."""
    with WpeSession(str(tmp_path), SEED) as w:
        _hold_the_track(w)
        used = _cpu_fraction(w.proc.pid, CPU_WINDOW_S)
        assert used < CPU_BOUND, "the editor used %.0f%% of a core with a button held" % (used * 100)
        w.key(_sgr(0, TRACK_COL, TRACK_ROW, press=False), delay=0.5)
        assert w.alive()


# @scenario SC-hold-end-5
def test_a_key_typed_during_a_hold_ends_it_and_is_read_once_after(tmp_path):
    """A key typed with the button down ends the hold and reaches the text
    once, whole."""
    with WpeSession(str(tmp_path), SEED) as w:
        _hold_the_track(w)
        w.key(TYPED, delay=0.8)
        used = _cpu_fraction(w.proc.pid, 1.0)
        assert used < CPU_BOUND, "the editor used %.0f%% of a core after the key" % (used * 100)
        w.key(_sgr(0, TRACK_COL, TRACK_ROW, press=False), delay=0.5)
        w.save()
        assert w.disk().count(TYPED.encode()) == 1, \
            "the key typed during the hold was not read exactly once"


# @scenario SC-hold-end-6
def test_esc_during_a_hold_ends_it_and_the_editor_stays_idle(tmp_path):
    """Esc typed with the button down ends the hold like any key; the editor
    does not spin, whatever the button does after, and it still ends on
    SIGTERM.  On the tree that excluded Esc from the keys that end a hold the
    editor used a whole core from the Esc on and never ended."""
    with WpeSession(str(tmp_path), SEED) as w:
        _hold_the_track(w)
        w.key("\x1b", delay=0.8)
        used = _cpu_fraction(w.proc.pid, 2.0)
        assert used < CPU_BOUND_AFTER_ESC, \
            "the editor used %.0f%% of a core after Esc in a hold" % (used * 100)
        w.key(_sgr(0, TRACK_COL, TRACK_ROW, press=False), delay=0.5)
        used = _cpu_fraction(w.proc.pid, 1.0)
        assert used < CPU_BOUND_AFTER_ESC, \
            "the editor used %.0f%% of a core after the release" % (used * 100)
        os.kill(w.proc.pid, signal.SIGTERM)
        status = _ended_by(w, signal.SIGTERM)
        assert status == -signal.SIGTERM, "the editor ended with status %r" % status


# @scenario SC-hold-end-7
def test_a_click_that_is_let_go_still_scrolls_a_page(tmp_path):
    """The owner's wait returns on the release: a click on the track moves
    the view a page, as before."""
    with WpeSession(str(tmp_path), SEED) as w:
        before = "\n".join(w.display())
        w.key(_sgr(0, TRACK_COL, TRACK_ROW), _sgr(0, TRACK_COL, TRACK_ROW, press=False),
              delay=0.7)
        after = "\n".join(w.display())
        assert after != before, "a click on the track scrolled nothing"
        assert w.alive()


# @scenario SC-hold-end-9
def test_a_build_that_ends_during_a_hold_is_shown_after_the_release(tmp_path):
    """A build started, a button held on the scrollbar track, the build ends:
    the editor reaps it at once and keeps its end (the trace says it was
    deferred), the compiler's line is not on the screen while the button is
    down, and it is painted after the release.  The compiler is a stand-in
    that waits at the row's gate.  On a hold that served nothing the build's
    end was not even seen until the release."""
    gate = program_gate.ProgramGate(tmp_path)
    bindir = tmp_path / "bin"
    bindir.mkdir()
    compiler = bindir / "gcc"
    compiler.write_text("#!/bin/sh\n%s\necho %s\nexit 1\n" % (gate.line("sh"), ENDED_MARK))
    compiler.chmod(0o755)
    trace = tmp_path / "ui.trace"
    env = {"XWPE_UI_TRACE": str(trace),
           "PATH": "%s:%s" % (bindir, os.environ.get("PATH", ""))}
    with WpeSession(str(tmp_path), SEED, env_extra=env, cols=COLS + 40) as w:
        w.key(F9, delay=1.0)
        w.key(_sgr(0, TRACK_COL, TRACK_ROW_BUILD), delay=0.6)
        gate.open(1)
        seen = wait_until(w, lambda: DEFERRED_TRACE in _read_text(trace), 10,
                          "the build's end to be kept behind the held button")
        assert seen, "the build's end was not served while the button was held"
        assert ENDED_MARK not in "\n".join(w.display(drain=0)), \
            "the compiler's line was drawn over the held button"
        assert w.alive()
        w.key(_sgr(0, TRACK_COL, TRACK_ROW_BUILD, press=False), delay=0.5)
        assert wait_screen(w, ENDED_MARK, 10), \
            "the compiler's line was not painted after the release"


# @scenario SC-hold-end-8
def test_sigterm_with_a_dialog_click_held_ends_the_editor(tmp_path):
    """Button down on a check box of the Editor-Options dialog, SIGTERM: the
    editor ends within a moment, by the signal, and the click does not toggle
    the box before the release."""
    with WpeSession(str(tmp_path), SEED) as w:
        w.key(ALT.OPTIONS, delay=0.8)
        w.key("\x1b[B", "\x1b[B", delay=0.3)
        w.key("\r", delay=0.9)
        assert "Show Endmark" in "\n".join(w.display()), "the dialog did not open"
        w.key(_sgr(0, DIALOG_BOX_COL, DIALOG_BOX_ROW), delay=0.6)
        used = _cpu_fraction(w.proc.pid, 1.0)
        assert used < CPU_BOUND, "the editor used %.0f%% of a core with a click held" % (used * 100)
        os.kill(w.proc.pid, signal.SIGTERM)
        status = _ended_by(w, signal.SIGTERM)
        assert status == -signal.SIGTERM, "the editor ended with status %r" % status
