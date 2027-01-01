"""The contextual Metals / language-server menu, grouped by surface.

xwpe surfaces the LSP actions the Borland way: a per-window bottom-bar entry
("Metals", named after the server) -- shown only while a language-server file is
the active window -- that opens a drop-up menu of every action.  Reach it by
clicking the entry OR with Alt-Q (which opens the same menu, like Alt-F opens
File).  This mirrors how the Messages bar shows Compile/Run and the Debug bar
shows Trace/Step.

Groups (like the other menu tests, by shortcut AND by mouse, plus variations):

  1. Visibility      -- a .scala window shows "Metals"; a .c window does not.
  2. Focus switching -- open a non-LSP file, the entry disappears; switch back
                        to the Scala window and it returns (the user's ask).
  3. Mouse           -- click the "Metals" bar entry -> the action popup opens
                        (titled after the server) listing every action.
  4. Keyboard        -- Alt-Q opens the menu; its letter then runs an action
                        (e.g. Alt-Q D = Definition; Metals-gated, slow).

Groups 1-3 need NO running server: the bar keys off the filename extension and
the popup is built locally; only SELECTING an action talks to Metals.  Must run
the `wpe` (programming-mode) binary so the bar action dispatches.

Run: WPE_BIN=../wpe python -m pytest -v tests/test_lsp_menu.py
"""
import os
import pty
import re

import pyte
import pytest

import gui_owner
from host_tools import needs
from test_lsp_on_the_loop import lsp_modal_stray_guard  # noqa: F401 (autouse: every row)
from test_utf8_border import SafeScreen
from wpe_driver import (SERVER_START_HEADING, SERVER_START_RUN_IT, F2_KEY,
                        SAVE_LANDS_S, file_identity, save_is_done,
                        send_reading, server_start_reads_keys, wait_trace, wait_until)

WPE_BIN = os.environ.get("WPE_BIN") or os.path.join(os.path.dirname(__file__), "..", "wpe")
COLS, ROWS = 80, 30
BOX_LOOK_S = 0.2     # how often a session looks whether the start box reads keys
ESC = "\033"


def _sgr_press(col, row):
    return "\033[<0;%d;%dM" % (col, row)      # SGR-1006 left press, 1-based


def _sgr_release(col, row):
    return "\033[<0;%d;%dm" % (col, row)


class _Wpe:
    """A wpe session that can open SEVERAL files, screenshot, click and type."""

    def __init__(self, workdir, files, eager=False, env=None, answer_box=True):
        """files: list of (name, body); all are created and opened together.
        eager=False disables the LSP eager-start-on-open so the no-server tests
        (and the Alt-Q-driven ones) keep their old behaviour; the dedicated
        eager test passes eager=True.

        Metals runs the folder's build, so the editor asks once per folder
        before it starts it; these rows test the menu and the server, not
        that box, so the session answers it with Run it as the user would
        (wpe_driver.SERVER_START_HEADING).  @answer_box=False leaves it to
        the row, which then answers it itself; @env adds to the editor's
        environment."""
        self._server_box_answered = not answer_box
        self._answers_box = answer_box
        self.workdir = workdir
        for name, body in files:
            with open(os.path.join(workdir, name), "w") as fh:
                fh.write(body)
        self.screen = SafeScreen(COLS, ROWS)
        self.stream = pyte.Stream(self.screen)
        self.master_fd, slave = pty.openpty()
        # The owner starts the editor with no eager language server; the
        # eager row removes that variable.
        extra_env = {} if not eager else {"XWPE_LSP_NO_EAGER": None}
        extra_env.update(env or {})
        self.owned = gui_owner.Terminal.start(
            gui_owner.current(), WPE_BIN, [n for n, _ in files], workdir,
            workdir, self.master_fd, slave, (COLS, ROWS), extra_env=extra_env,
            on_output=gui_owner.screen_feeder(self.stream),
            read_in_waits=True)
        self.proc = self.owned.proc
        os.close(slave)
        self.drain(1.6)

    def drain(self, timeout):
        """Read for @timeout, answering the start box as soon as it reads
        keys: that is said in the trace and need not come with new output."""
        while timeout > 0:
            gui_owner.read_for(min(timeout, BOX_LOOK_S), "the editor's answer")
            self._answer_server_box()
            timeout -= BOX_LOOK_S

    def _answer_server_box(self):
        """Run it, once, while the language server's start box is up."""
        if not self._answers_box:
            return
        if SERVER_START_HEADING not in "\n".join(self.screen.display):
            self._server_box_answered = False
            return
        if (not self._server_box_answered
                and server_start_reads_keys(self.owned.env.get("XWPE_UI_TRACE"))):
            self._server_box_answered = True
            os.write(self.master_fd, SERVER_START_RUN_IT.encode())

    def _read_for(self, seconds, settle=0.0):
        """The reading a wait of the driver does of a session."""
        self.drain(seconds)

    def key(self, s, delay=0.4):
        send_reading(self.master_fd, s.encode(), self.drain)
        self.drain(delay)

    def saved_text(self, name, key=F2_KEY, delay=0.4):
        """Press the save key and return the file @name once the editor has
        written it and let go of it (the owner's wait, as WpeSession's)."""
        path = os.path.join(self.workdir, name)
        before = file_identity(path)
        self.key(key, delay=delay)
        assert wait_until(self, lambda: save_is_done(self.proc.pid, before, path),
                          tmo=SAVE_LANDS_S,
                          what="the editor to rewrite %s" % path), \
            "the save did not rewrite %s in time" % path
        with open(path) as fh:
            return fh.read()

    def click(self, col, row):
        os.write(self.master_fd, _sgr_press(col, row).encode())
        self.drain(0.2)
        os.write(self.master_fd, _sgr_release(col, row).encode())
        self.drain(0.6)

    def display(self):
        return self.screen.display

    def text(self):
        return "\n".join(self.screen.display)

    def find(self, needle):
        """1-based (col,row) of the first cell of `needle`, or None."""
        for y, line in enumerate(self.screen.display):
            x = line.find(needle)
            if x >= 0:
                return (x + 1, y + 1)
        return None

    def status_bar(self):
        return self.screen.display[ROWS - 1]

    def title(self):
        return self.screen.display[1]

    def alive(self):
        return self.proc.poll() is None

    def close(self):
        self.owned.end_for_row()
        try:
            os.close(self.master_fd)
        except Exception:
            pass


# --------------------------------------------------------------------------
# Group 1: contextual visibility
# --------------------------------------------------------------------------
def test_scala_window_shows_metals_entry(tmp_path):
    w = _Wpe(str(tmp_path), [("Demo.scala", "object Demo\n")])
    try:
        assert w.alive(), "wpe died opening a .scala file"
        assert "Metals" in w.status_bar(), \
            "Scala window should show the 'Metals' status-bar entry\n%s" % w.text()
    finally:
        w.close()


def test_c_window_has_no_metals_entry(tmp_path):
    w = _Wpe(str(tmp_path), [("t.c", "int main(void){return 0;}\n")])
    try:
        assert w.alive(), "wpe died opening a .c file"
        assert "Metals" not in w.status_bar(), \
            "Non-LSP window must NOT show the 'Metals' entry\n%s" % w.text()
    finally:
        w.close()


# --------------------------------------------------------------------------
# Group 2: focus switching -- the entry follows the active window
# --------------------------------------------------------------------------
def test_metals_entry_follows_active_window(tmp_path):
    """Open a .scala and a .c together; the 'Metals' entry must be present for
    exactly ONE of the two windows (the Scala one -- a .c never shows it, see
    test_c_window_has_no_metals_entry) and must RETURN when we switch back to it.
    Window identity by title is unreliable with tiled windows, so we assert the
    contextual toggle directly: the two windows differ, and the entry reappears."""
    w = _Wpe(str(tmp_path), [("Main.scala", "object Main\n"),
                             ("plain.c", "int x;\n")])
    try:
        assert w.alive(), "wpe died opening two files"
        w.key("\0331", delay=0.6)               # Alt-1: jump to window 1
        m1 = "Metals" in w.status_bar()
        w.key("\0332", delay=0.6)               # Alt-2: jump to window 2
        m2 = "Metals" in w.status_bar()
        assert m1 != m2, (
            "the 'Metals' entry must be contextual: present for the Scala window "
            "only, not for both/neither (win1=%s win2=%s)" % (m1, m2))
        # switch back to whichever window had it -> it must come back
        back = "\0331" if m1 else "\0332"
        w.key(back, delay=0.6)
        assert "Metals" in w.status_bar(), \
            "the 'Metals' entry did not return when switching back to the Scala window"
    finally:
        w.close()


# --------------------------------------------------------------------------
# Group 3: mouse -- click the bar entry, the action popup opens
# --------------------------------------------------------------------------
def test_mouse_click_opens_action_dropdown(tmp_path):
    """Clicking the 'Metals' bar entry opens a top-menu-style dropdown that
    unfolds UPWARD from the bar (not a centered dialog) listing every action --
    no running server needed to display it."""
    w = _Wpe(str(tmp_path), [("Demo.scala", "object Demo\n")])
    try:
        pos = w.find("Metals")
        assert pos, "no 'Metals' entry on the bar\n%s" % w.text()
        w.click(pos[0] + 1, pos[1])             # click inside the label
        rows = w.display()
        body = "\n".join(rows)
        for action in ("Diagnostics", "Go to Definition", "Hover", "References",
                       "Incoming calls", "Outgoing calls", "Supertypes",
                       "Subtypes", "Expand selection", "Inlay hints",
                       "Semantic colours", "Rename", "Format"):
            assert action in body, \
                "action %r missing from the menu dropdown\n%s" % (action, body)
        # it is a pull-UP anchored at the bar: the LAST visible menu item sits
        # just above the status bar (lower screen), not centered like the old
        # dialog.  Find the LAST row containing an Alt-Q shortcut label rather
        # than pinning a specific item name -- the menu has grown new actions
        # ("Next problem", "Prev problem") over time, so hard-coding "Format"
        # (once last, now mid-list) would lock the test to a stale layout.
        last_row = max(i for i, r in enumerate(rows) if "Alt-Q " in r and "Quit" not in r)
        assert last_row >= ROWS - 4, \
            "dropdown should bottom-anchor at the bar (last item row=%d of %d)\n%s" \
            % (last_row, ROWS, body)
        w.key(ESC, delay=0.4)                   # close it cleanly
        assert w.alive(), "wpe died after opening/closing the menu"
    finally:
        w.close()


# --------------------------------------------------------------------------
# Group 4: keyboard -- Alt-Q + letter runs an action (needs a real Metals)
# --------------------------------------------------------------------------
@needs("metals", "scala-cli")
def test_keyboard_altq_definition_jumps(tmp_path):
    """The keyboard equivalent of the menu: Alt-Q E to start Metals, then Alt-Q D
    on a use of a symbol jumps to its definition (same file here, for speed)."""
    (tmp_path / "project.scala").write_text("//> using jvm temurin:21\n")
    w = _Wpe(str(tmp_path), [("Demo.scala",
        "object Demo:\n  val z = greeting(\"x\")\n  def greeting(n: String): String = n\n")])
    try:
        w.key("\033q", delay=0.4)
        w.key("e", delay=150.0)                 # start Metals + first compile
        w.drain(3.0)
        assert w.alive(), "wpe died starting Metals"
        # position on the use of `greeting` via Find (Alt-S f), prefix so the
        # cursor lands inside the identifier
        w.key("\033s", delay=0.6)
        w.key("f", delay=0.6)
        for ch in "greet":
            w.key(ch, delay=0.05)
        w.key("\r", delay=1.0)
        w.key("\033q", delay=0.4)
        w.key("d", delay=4.0)
        w.drain(2.0)
        cur = w.screen.cursor
        rows = w.display()
        row = rows[cur.y] if 0 <= cur.y < len(rows) else ""
        assert "def greeting" in row, \
            "Alt-Q D did not jump to the definition (row=%r)\n%s" % (row, w.text())
    finally:
        w.close()


@needs("metals", "scala-cli")
def test_keyboard_altq_inlay_hints(tmp_path):
    """Alt-Q Y toggles end-of-line inlay hints: the inferred type of an
    un-annotated `val` shows up at the end of its line.  Self-contained file
    (no cross-file indexing) pinned to the 3.3 LTS PC so the type resolves
    cleanly.  `: Int` appears ONLY as the hint -- the source never writes it --
    so its presence proves the overlay rendered.  Needs a real Metals (slow)."""
    (tmp_path / "project.scala").write_text(
        "//> using scala 3.3.7\n//> using jvm temurin:21\n")
    w = _Wpe(str(tmp_path), [("Demo.scala",
        "object Demo:\n"
        "  def main(a: Array[String]): Unit =\n"
        "    val n = 1 + 1\n"
        "    println(n)\n")])
    try:
        w.key("\033q", delay=0.4)
        w.key("e", delay=150.0)                 # Alt-Q E: start Metals + compile
        w.drain(3.0)
        assert w.alive(), "wpe died starting Metals"
        w.key("\033q", delay=0.4)
        w.key("y", delay=10.0)                  # Alt-Q Y: toggle inlay hints on
        w.drain(3.0)
        body = "\n".join(w.display())
        assert ": Int" in body, \
            "inlay hint ': Int' for `val n` did not render at end-of-line\n%s" \
            % w.text()
    finally:
        w.close()


@needs("metals", "scala-cli")
def test_worksheet_shows_evaluation_results(tmp_path):
    """#187: open a .worksheet.sc, start Metals, and the per-line EVALUATION
    results appear at end-of-line -- automatic, no Alt-Q Y.  Metals delivers
    them as inlay hints (the decoration protocol is gone since Metals 1.3), so
    xwpe auto-enables the inlay overlay for a worksheet.  `val a = 5 + 7` has no
    `12` in the source, so seeing `12` at a line end proves the evaluation hint
    rendered through the end-of-line overlay.  Needs a real Metals (slow)."""
    (tmp_path / "project.scala").write_text(
        "//> using scala 3.3.7\n//> using jvm temurin:21\n")
    w = _Wpe(str(tmp_path), [("ex.worksheet.sc",
        "val a = 5 + 7\n"
        "val b = a * 2\n")])
    try:
        w.key("\033q", delay=0.4)
        w.key("e", delay=160.0)                 # Alt-Q E: start Metals + evaluate
        w.drain(15.0)                           # eval + the fd-loop fetch/repaint
        assert w.alive(), "wpe died starting Metals"
        # NO edits: the results must appear on their own (the fd-loop fetches the
        # inlay hints when Metals evaluates and repaints+flushes the screen).
        body = "\n".join(w.display())
        assert "12" in body, \
            "worksheet result '12' (5 + 7) did not render at end-of-line\n%s" \
            % w.text()
    finally:
        w.close()


@needs("metals", "scala-cli")
def test_worksheet_opened_with_project_file_evaluates(tmp_path):
    """#187 multi-file: opening a worksheet ALONGSIDE the project file (the
    natural flow -- the project file is opened first and eager-starts Metals for
    it, then the worksheet is opened) must still evaluate the worksheet.  It used
    to leave the session pointed at the first file, so the worksheet showed
    nothing; now a worksheet in the same workspace is re-focused without
    restarting Metals.  Both files are opened (worksheet last = active), eager
    on, no Alt-Q -- the '12' must appear on its own.  Needs a real Metals."""
    (tmp_path / "project.scala").write_text(
        "//> using scala 3.3.7\n//> using jvm temurin:21\n")
    w = _Wpe(str(tmp_path),
             [("Demo.scala", "object Demo:\n  val z = 1\n"),
              ("ex.worksheet.sc", "val a = 5 + 7\n")],
             eager=True)
    try:
        w.drain(170.0)                          # cold start + focus + evaluate
        body = "\n".join(w.display())
        assert "12" in body, \
            "worksheet opened with the project file did not evaluate\n%s" % w.text()
        assert w.alive()
    finally:
        w.close()


@needs("metals", "scala-cli")
def test_async_start_keeps_editor_responsive(tmp_path):
    """#196 (the headline): the first LSP action starts Metals in the BACKGROUND
    and returns at once -- the editor must keep accepting keystrokes while the
    JVM boots, not freeze for the ~1-3 min cold start.  Kick the start off, then
    type into the buffer DURING the boot and confirm the text lands well before
    the server could possibly be ready.  Under the old synchronous start the
    keys would queue behind the frozen call and not appear until ~150s later, so
    seeing them within seconds proves the freeze is gone."""
    (tmp_path / "project.scala").write_text(
        "//> using scala 3.3.7\n//> using jvm temurin:21\n")
    w = _Wpe(str(tmp_path), [("Demo.scala", "object Demo\n")])
    try:
        w.key("\033q", delay=0.4)
        w.key("e", delay=2.0)                   # Alt-Q E: kick off the async start
        w.drain(1.0)
        assert w.alive(), "wpe died kicking off the async start"
        # Metals is booting now (not ready for ~30-60s).  Type during the boot:
        for ch in "ZZZTOP":
            w.key(ch, delay=0.2)
        w.drain(12.0)                           # generous: allow brief JVM-boot silence
        body = "\n".join(w.display())
        assert "ZZZTOP" in body, \
            "editor did not accept keystrokes during the Metals cold start " \
            "(the async start is not keeping the input loop alive)\n%s" % w.text()
        assert w.alive(), "wpe died while Metals was starting"
    finally:
        w.close()


def test_dead_server_does_not_spin(tmp_path, monkeypatch):
    """Robustness: if the language server exits immediately (crash, bad setup,
    an unsaved worksheet with no build), xwpe must NOT spin the input loop at
    100% CPU on the dead fd -- it detects the EOF, tears the session down and
    stays responsive.  PATH points at a fake 'metals' that exits at once;
    opening a .scala (eager on) spawns it, it dies, and the editor must still
    accept keystrokes (under the old bug the spin starved stdin and 'HELLO'
    would never appear).  Needs no real Metals."""
    fake = tmp_path / "bin"
    fake.mkdir()
    ran = tmp_path / "ran"
    (fake / "metals").write_text("#!/bin/sh\necho ran >> '%s'\nexit 0\n" % ran)
    (fake / "metals").chmod(0o755)
    monkeypatch.setenv("PATH", str(fake) + os.pathsep + os.environ["PATH"])
    w = _Wpe(str(tmp_path), [("Demo.scala", "object Demo\n")], eager=True)
    try:
        # The event the row means: the fake server has run and the editor has
        # seen it end.  No fixed time stands in for it.
        assert wait_until(w, lambda: ran.exists() and SERVER_ENDED in "\n".join(w.display()),
                          tmo=SERVER_ENDS_S,
                          what="the fake server to have run and ended"), w.text()
        for ch in "HELLO":
            w.key(ch, delay=0.15)
        assert wait_until(w, lambda: "HELLO" in "\n".join(w.display()), tmo=SERVER_ENDS_S,
                          what="HELLO in the file"), \
            "editor did not accept keys after the server died -- it is spinning\n%s" \
            % w.text()
        assert w.alive(), "wpe died after the language server exited"
    finally:
        w.close()


# The words of the Messages window when the editor has seen the server end,
# and the longest the row waits for it.
SERVER_ENDED = "Language server stopped"
SERVER_ENDS_S = 30
# The start box's name, which a test hold names to stop the editor just before
# the box reads its first key (XWPE_UI_HOLD=<name>=<fifo>).
START_BOX = "Command from this folder"
# The ways a user types for his file, one unit each.
BACKSPACE = "\x7f"
PASTE_OPEN, PASTE_CLOSE = "\033[200~", "\033[201~"
# More characters than the store of kept keys holds (WPE_PAINT_KEPT_MAX), and
# the words the bottom row then says; the kept text is given back first.
PASTE_TOO_LONG = 70000
LOST_WORDS = "characters typed while the question was up were lost"
FULL_WORDS = "Nearly full: soon no more of your text is kept."
KEPT_GIVEN_BACK_S = 60

def _fake_server(tmp_path, monkeypatch):
    """A `metals` first on PATH that ends at once."""
    fake = tmp_path / "bin"
    fake.mkdir()
    (fake / "metals").write_text("#!/bin/sh\nexit 0\n")
    (fake / "metals").chmod(0o755)
    monkeypatch.setenv("PATH", str(fake) + os.pathsep + os.environ["PATH"])


def _held_start_box(tmp_path, monkeypatch, files=(("Demo.scala", "object Demo\n"),)):
    """(session, trace path, release): a Scala file opened with the start box
    held just before its first read, the session not answering it.  @files
    are opened in order; the box is asked when the Scala one opens.

    The editor stops there by the order of events, not by a time, so what the
    row types next was typed before the box was read."""
    _fake_server(tmp_path, monkeypatch)
    fifo = tmp_path / "box.fifo"
    os.mkfifo(str(fifo))
    trace = tmp_path / "ui.trace"
    w = _Wpe(str(tmp_path), list(files), eager=True, answer_box=False,
             env={"XWPE_UI_TRACE": str(trace), "XWPE_UI_HOLD": "%s=%s" % (START_BOX, fifo)})
    assert wait_trace(w, trace, "hold %s" % START_BOX, 20), gui_owner.trace_text(trace)
    keeper = os.open(str(fifo), os.O_RDWR)

    def release():
        os.write(keeper, b"x")
        os.close(keeper)
    return w, trace, release


def _the_file_reads(w, text):
    """True once the editor's window shows @text."""
    return wait_until(w, lambda: text in "\n".join(w.display()), tmo=SERVER_ENDS_S,
                      what="%r in the file" % text)


def _answer_start_box(w, trace):
    """Run it (Alt and its letter answer at once), and wait for the box to go."""
    os.write(w.master_fd, SERVER_START_RUN_IT.encode())
    assert wait_until(w, lambda: SERVER_START_HEADING not in "\n".join(w.display()),
                      tmo=SERVER_ENDS_S, what="the start box to close")


def test_letters_typed_before_during_and_after_the_start_box_reach_the_file(tmp_path, monkeypatch):
    """The language server's start question opens by itself, at the opening of
    the file, and takes no plain key: Run it is Alt-R or Tab then Enter.  What
    he types for his file is not an answer and is not lost: HE before the box
    is read, LL, a digit, a blank and two Backspaces while it is up, and O
    after it, are HELLO in his file, in the order he typed them."""
    w, trace, release = _held_start_box(tmp_path, monkeypatch)
    try:
        for ch in "HE":
            w.key(ch, delay=0.1)
        release()
        assert wait_trace(w, trace, "ask %s dropped=" % START_BOX, 20), gui_owner.trace_text(trace)
        assert SERVER_START_HEADING in "\n".join(w.display()), w.text()
        for ch in ("L", "L", "7", " ", BACKSPACE, BACKSPACE, "\u00e9"):
            w.key(ch, delay=0.15)
        _answer_start_box(w, trace)
        w.key("O", delay=0.15)
        assert _the_file_reads(w, "HELL\u00e9Oobject Demo"), w.text()
        assert w.alive()
    finally:
        w.close()


def test_a_return_and_a_paste_typed_while_the_start_box_is_up_reach_the_file(tmp_path, monkeypatch):
    """Return in the box's first second is a line break of his text, and a
    paste in brackets is pasted text: neither answers the question and both
    are in the file when it is gone."""
    w, trace, release = _held_start_box(tmp_path, monkeypatch)
    try:
        release()
        assert SERVER_START_HEADING in "\n".join(w.display()), w.text()
        w.key("\r", delay=0.15)
        w.key(PASTE_OPEN + "AB" + PASTE_CLOSE, delay=0.3)
        _answer_start_box(w, trace)
        assert _the_file_reads(w, "ABobject Demo"), w.text()
    finally:
        w.close()


TAB = "\t"
F3_KEY = "\033OR"
CTRL_W = "\x17"
DROPPED_WORDS = "typed to a window that is gone were dropped"
# The box's line once he has typed text: the file it goes to, and what answers.
HOW_WORDS = "Alt-R runs it, Esc closes this"
TEXT_WORDS = "Your text goes to Demo.scala. " + HOW_WORDS


# A pause long enough to be the second with no key the question waits for: the
# rule is a time of the user's, and the editor reads the whole while.
PAUSE_S = 1.4


def _wait_quiet_again(w, trace):
    """The user stops typing for the second the question waits for."""
    w.drain(PAUSE_S)


def _wait_first_quiet(w, trace):
    """The same, for the question just drawn."""
    w.drain(PAUSE_S)


def _start_box_is_up(w):
    return SERVER_START_HEADING in "\n".join(w.display())


def test_a_tab_in_the_middle_of_a_word_is_his_text(tmp_path, monkeypatch):
    """Tab typed inside typing, before the quiet second, moves nothing in the
    box: it is a Tab of his text, like the letters around it."""
    w, trace, release = _held_start_box(tmp_path, monkeypatch)
    try:
        release()
        assert wait_trace(w, trace, "ask %s dropped=" % START_BOX, 20), gui_owner.trace_text(trace)
        for ch in ("a", "b", TAB, "c", "d"):
            w.key(ch, delay=0.15)
        assert _start_box_is_up(w), w.text()
        _answer_start_box(w, trace)
        assert wait_until(w, lambda: re.search(r"ab\s+cdobject Demo", "\n".join(w.display())),
                          tmo=SERVER_ENDS_S, what="ab, a Tab and cd in the file"), w.text()
    finally:
        w.close()


def test_a_tab_a_letter_and_enter_in_his_typing_run_nothing_and_are_all_in_the_file(tmp_path, monkeypatch):
    """Tab at the start of a line, letters, then Enter: nothing is chosen, the
    box stays and the file has all of it, the Enter as a line break."""
    w, trace, release = _held_start_box(tmp_path, monkeypatch)
    try:
        release()
        assert wait_trace(w, trace, "ask %s dropped=" % START_BOX, 20), gui_owner.trace_text(trace)
        for ch in (TAB, "x", "y", "\r"):
            w.key(ch, delay=0.15)
        assert _start_box_is_up(w), w.text()
        assert "startcmd answer" not in gui_owner.trace_text(trace), gui_owner.trace_text(trace)
        _answer_start_box(w, trace)
        assert wait_until(w, lambda: re.search(r"xy[^\n]*\n[^\n]*object Demo", "\n".join(w.display())),
                          tmo=SERVER_ENDS_S, what="xy, a line break and the text"), w.text()
    finally:
        w.close()


# The paces a user types at, in seconds between keys: a burst, and slower than the
# second the box waits for.
PACES = (0.05, 0.3, 0.9, 1.2, 2.0)
# Typing that is code, not an answer: a, Enter, Tab, Enter.
CODE_KEYS = ("a", "\r", TAB, "\r")


@pytest.mark.parametrize("pace", PACES)
def test_code_typed_under_the_start_box_runs_nothing_at_any_pace(tmp_path, monkeypatch, pace):
    """a, Enter, Tab, Enter at every pace: the first key is text, so Tab and
    Enter are text for as long as the box stands, nothing answers it, and all of it
    is in his file when Alt-R answers."""
    w, trace, release = _held_start_box(tmp_path, monkeypatch)
    try:
        release()
        assert wait_trace(w, trace, "ask %s dropped=" % START_BOX, 20), gui_owner.trace_text(trace)
        if pace > 1.0:
            _wait_first_quiet(w, trace)
        for ch in CODE_KEYS:
            w.key(ch, delay=pace)
        assert _start_box_is_up(w), w.text()
        assert "startcmd answer" not in gui_owner.trace_text(trace), gui_owner.trace_text(trace)
        _answer_start_box(w, trace)
        assert wait_until(w, lambda: re.search(r"a[^\n]*\n[^\n]*\n[^\n]*object Demo", "\n".join(w.display())),
                          tmo=SERVER_ENDS_S, what="a, a line break, a Tab line and the text"), w.text()
    finally:
        w.close()


@pytest.mark.parametrize("pace", PACES)
def test_tab_tab_enter_on_an_empty_line_runs_nothing_and_is_all_in_the_file(tmp_path, monkeypatch, pace):
    """Two Tabs and Enter before any other key, at any pace, with a pause
    before them: no key but Alt with its letter, a click and Esc answers the
    box, so nothing runs, the box stays, and all three keys are in the file
    (the indent of two Tabs, then a line break)."""
    w, trace, release = _held_start_box(tmp_path, monkeypatch)
    try:
        release()
        assert wait_trace(w, trace, "ask %s dropped=" % START_BOX, 20), gui_owner.trace_text(trace)
        _wait_first_quiet(w, trace)
        for key in (TAB, TAB, "\r"):
            w.key(key, delay=pace)
        assert _start_box_is_up(w), w.text()
        assert "startcmd answer" not in gui_owner.trace_text(trace), gui_owner.trace_text(trace)
        _answer_start_box(w, trace)
        assert wait_until(w, lambda: _first_text_row_is_blank_and_indented(w), tmo=SERVER_ENDS_S,
                          what="the Tabs, a line break and the text"), w.text()
    finally:
        w.close()


def _first_text_row_is_blank_and_indented(w):
    """The window's first text row holds only the indent of the Tabs and the
    row below it holds the text: the line break is in the file."""
    rows = [row for row in w.display() if "object Demo" in row]
    return len(rows) == 1 and w.display().index(rows[0]) >= 3


@pytest.mark.parametrize("command", [("\033f", "s"), (F2_KEY,)], ids=["alt_f_s", "f2"])
def test_a_command_key_typed_under_the_start_box_does_what_it_would_without_it(tmp_path, monkeypatch, command):
    """abc, then Alt-F and s (or F2) under the box, then Esc: Alt with a letter
    that no button owns is one of his keys like F2 and Ctrl-S, kept in its place,
    so when the box is gone abc is in the file and the file is saved."""
    w, trace, release = _held_start_box(tmp_path, monkeypatch)
    path = tmp_path / "Demo.scala"
    try:
        release()
        assert wait_trace(w, trace, "ask %s dropped=" % START_BOX, 20), gui_owner.trace_text(trace)
        for key in ("a", "b", "c") + command:
            w.key(key, delay=0.2)
        assert _start_box_is_up(w), w.text()
        assert "startcmd answer" not in gui_owner.trace_text(trace), gui_owner.trace_text(trace)
        w.key("\033", delay=0.4)
        assert wait_until(w, lambda: path.read_text() == "abcobject Demo\n", tmo=SERVER_ENDS_S,
                          what="the file to be saved with abc"), (path.read_text(), w.text())
    finally:
        w.close()


def test_keys_kept_for_a_window_that_ends_in_between_are_dropped_and_counted(tmp_path, monkeypatch):
    """Ctrl-W, then z, typed under the box: the first closes the window he was
    typing in, so the z has no window.  It is dropped and the bottom row says
    so; it never reaches a window that took the place of the closed one, and
    the editor stands (under the sanitizer, no use of the freed window)."""
    w, trace, release = _held_start_box(tmp_path, monkeypatch)
    try:
        release()
        assert wait_trace(w, trace, "ask %s dropped=" % START_BOX, 20), gui_owner.trace_text(trace)
        for key in (CTRL_W, "z"):
            w.key(key, delay=0.2)
        _answer_start_box(w, trace)
        assert wait_until(w, lambda: DROPPED_WORDS in "\n".join(w.display()), tmo=SERVER_ENDS_S,
                          what="the bottom row to say the key was dropped"), w.text()
        assert w.alive(), w.text()
    finally:
        w.close()


def test_a_long_name_of_wide_letters_is_cut_on_a_whole_letter_in_the_boxs_line(tmp_path, monkeypatch):
    """The file his text goes to has a name of 42 wide letters: the box's line
    cuts it on a whole letter, with the cut mark, and draws no stray byte."""
    name = "\u65e5\u672c\u8a9e" * 14 + ".scala"
    w, trace, release = _held_start_box(tmp_path, monkeypatch, files=((name, "object Demo\n"),))
    try:
        release()
        assert wait_trace(w, trace, "ask %s dropped=" % START_BOX, 20), gui_owner.trace_text(trace)
        w.key("a", delay=0.2)
        assert wait_until(w, lambda: "Your text goes to" in "\n".join(w.display()), tmo=SERVER_ENDS_S,
                          what="the box's line about his text"), w.text()
        screen = "\n".join(w.display())
        assert "\\x" not in screen and "\ufffd" not in screen, screen
        assert "\u65e5\u672c\u8a9e..." in screen or "..." in screen.split("Your text goes to")[1].split("\n")[0], screen
    finally:
        w.close()


def test_the_box_says_from_the_start_how_it_is_answered_and_then_where_his_text_goes(tmp_path, monkeypatch):
    """The box's own line says Alt-R runs it and Esc closes it before any key;
    after his first key it also names the file his text goes to."""
    w, trace, release = _held_start_box(tmp_path, monkeypatch)
    try:
        release()
        assert wait_trace(w, trace, "ask %s dropped=" % START_BOX, 20), gui_owner.trace_text(trace)
        assert wait_until(w, lambda: HOW_WORDS in "\n".join(w.display()), tmo=SERVER_ENDS_S,
                          what="the box's line about how it is answered"), w.text()
        w.key("a", delay=0.2)
        assert wait_until(w, lambda: TEXT_WORDS in "\n".join(w.display()), tmo=SERVER_ENDS_S,
                          what="the box's line about his text"), w.text()
    finally:
        w.close()


def test_keys_behind_the_first_kept_one_go_where_it_led(tmp_path, monkeypatch):
    """F3, a name, Enter, ZZ under the box: F3 brings the first window to the
    front, and ZZ goes where the Enter led, into the file that was opened."""
    (tmp_path / "one.txt").write_text("one\n")
    w, trace, release = _held_start_box(tmp_path, monkeypatch)
    try:
        release()
        assert wait_trace(w, trace, "ask %s dropped=" % START_BOX, 20), gui_owner.trace_text(trace)
        for keys in (F3_KEY, "one.txt", "\r", "ZZ"):
            w.key(keys, delay=0.3)
        _answer_start_box(w, trace)
        assert wait_until(w, lambda: _some_window_shows(w, "ZZone"), tmo=SERVER_ENDS_S,
                          what="ZZ in one.txt"), w.text()
        assert "ZZobject Demo" not in "\n".join(w.display()), w.text()
    finally:
        w.close()


def test_a_paste_past_the_stores_room_says_how_many_characters_were_lost(tmp_path, monkeypatch):
    """More characters pasted under the box than the store keeps: the first
    ones are in the file, and the bottom row says how many were lost, after
    the kept text is given back."""
    w, trace, release = _held_start_box(tmp_path, monkeypatch)
    try:
        release()
        assert wait_trace(w, trace, "ask %s dropped=" % START_BOX, 20), gui_owner.trace_text(trace)
        w.key(PASTE_OPEN + "a" * PASTE_TOO_LONG + PASTE_CLOSE, delay=0.3)
        assert wait_until(w, lambda: "question kept a key" in gui_owner.trace_text(trace),
                          tmo=SERVER_ENDS_S, what="the paste to be kept")
        # While the box stands it tells him that no more is kept, before the rest is lost.
        assert wait_until(w, lambda: FULL_WORDS in " ".join(w.display()), tmo=KEPT_GIVEN_BACK_S,
                          what="the box to say that no more of his text is kept"), w.text()
        _answer_start_box(w, trace)
        assert wait_until(w, lambda: LOST_WORDS in " ".join(w.display()), tmo=KEPT_GIVEN_BACK_S,
                          what="the words about the lost characters"), w.text()
    finally:
        w.close()


def _some_window_shows(w, text):
    """Say whether a window shows @text, trying Alt-2, 3 and 4 when it is
    covered: the server's start brings the Scala window up after the keys."""
    if text in "\n".join(w.display()):
        return True
    for digit in "234":
        w.key("\033" + digit, delay=0.3)
        if text in "\n".join(w.display()):
            return True
    return False


def _alt_one_shows(w, text):
    """Press Alt-1 (the first window) and say whether @text is on the screen:
    a wait may type, and the editor is busy for a moment after a start."""
    if text in "\n".join(w.display()):
        return True
    w.key("\0331", delay=0.4)
    return text in "\n".join(w.display())


def test_text_typed_under_the_start_box_goes_to_the_window_he_sees(tmp_path, monkeypatch):
    """Two Scala files on the command line: the box is asked over the first,
    and the second opens only when it is answered.  What he types is for the
    window he sees, and that window is in front when the box is gone."""
    w, trace, release = _held_start_box(
        tmp_path, monkeypatch, files=(("Demo.scala", "object Demo\n"), ("Other.scala", "object Other\n")))
    try:
        release()
        assert wait_trace(w, trace, "ask %s dropped=" % START_BOX, 20), gui_owner.trace_text(trace)
        for ch in ("Q", "Z"):
            w.key(ch, delay=0.15)
        _answer_start_box(w, trace)
        assert wait_until(w, lambda: "Other.scala" in "\n".join(w.display()), tmo=SERVER_ENDS_S,
                          what="the second file to open")
        assert wait_until(w, lambda: _alt_one_shows(w, "QZobject Demo"), tmo=SERVER_ENDS_S,
                          what="Alt-1 to show the window he saw under the box"), w.text()
        assert "QZobject Other" not in "\n".join(w.display()), w.text()
    finally:
        w.close()


def test_the_key_that_answers_the_start_box_is_not_kept_for_the_file(tmp_path, monkeypatch):
    """What acts on the box (Alt and its letter) is its answer and no text of
    his: nothing of it reaches the file."""
    w, trace, release = _held_start_box(tmp_path, monkeypatch)
    try:
        release()
        assert wait_trace(w, trace, "ask %s dropped=" % START_BOX, 20), gui_owner.trace_text(trace)
        os.write(w.master_fd, SERVER_START_RUN_IT.encode())
        assert wait_until(w, lambda: SERVER_START_HEADING not in "\n".join(w.display()),
                          tmo=SERVER_ENDS_S, what="the start box to close")
        assert _the_file_reads(w, "object Demo"), w.text()
        assert "robject Demo" not in "\n".join(w.display()), w.text()
    finally:
        w.close()


def test_eager_start_skips_non_lsp_file(tmp_path):
    """#210 gating: with eager-start ENABLED, opening a file whose language has
    no server (a .pl) must spawn nothing and stay instant -- the bar shows no
    Metals entry and no 'Starting language server' appears.  Perl has compile
    support but NO LSP descriptor, so it tests the language gate regardless of
    which servers are installed (a .c eager-starts clangd where it is present,
    so it can no longer prove the gate)."""
    w = _Wpe(str(tmp_path), [("hello.pl", "print \"hello\\n\";\n")], eager=True)
    try:
        w.drain(2.5)
        body = "\n".join(w.display())
        assert "Starting language server" not in body, \
            "eager start fired for a non-LSP .pl file\n%s" % w.text()
        assert "Metals" not in body, \
            "a .pl window must not show the Metals bar\n%s" % w.text()
        assert w.alive(), "wpe died opening a .pl file"
    finally:
        w.close()


def test_error_box_brackets_the_lsp_modal_guard(tmp_path, request):
    """A message box (e_error) suspends the async LSP fd-loop's painting too.

    Most LSP actions report an empty result through an e_error box ("No references
    found", "No hover information", ...), shown right after the action while the
    server may still be streaming -- so a Metals update must not draw under the
    box.  e_error runs its own getch loop over a box that pushes no window, so it
    brackets the modal-depth guard like e_opt_kst / WpeHandleSubmenu.

    Deterministic trigger needing no server: Alt-Q on a .pl (no LSP descriptor)
    pops the "unsupported file type" e_error box.  Assert via XWPE_UI_TRACE that
    opening it enters the guard and dismissing it leaves, balanced."""
    trace = tmp_path / "ui.trace"
    # The row's environment channel: every editor this row starts has the trace.
    gui_owner.current().row_env(request)["XWPE_UI_TRACE"] = str(trace)
    w = _Wpe(str(tmp_path), [("hello.pl", "print \"hi\\n\";\n")])
    try:
        w.key("\033q", delay=0.3)          # Alt-Q prefix
        w.key("?", delay=0.6)              # -> e_lsp_ui_menu -> e_error (no server)
        body = w.text()
        assert "unsupported file type" in body, \
            "Alt-Q on a server-less file did not pop the e_error box\n%s" % body
        w.key("\033", delay=0.4)           # dismiss the box
        log = trace.read_text() if trace.exists() else ""
        enters = log.count("modal enter")
        leaves = log.count("modal leave")
        assert enters >= 1, \
            "the e_error box did not enter the LSP modal guard:\n%s" % log
        assert enters == leaves, \
            "LSP modal guard not balanced (enter=%d leave=%d):\n%s" \
            % (enters, leaves, log)
    finally:
        w.close()


@needs("metals", "scala-cli")
def test_eager_start_on_open_boots_metals(tmp_path):
    """#210 (the '3' of 3+1): just OPENING a .scala boots Metals in the
    background -- NO Alt-Q.  We press no LSP key at all; the 'Starting language
    server ...' notice appearing on its own proves the open alone kicked off the
    server (full readiness, the slow part, is covered by the other Metals
    tests).  Needs a real Metals."""
    (tmp_path / "project.scala").write_text(
        "//> using scala 3.3.7\n//> using jvm temurin:21\n")
    w = _Wpe(str(tmp_path), [("Demo.scala", "object Demo:\n  val x = 1\n")],
             eager=True)
    try:
        w.drain(20.0)                           # no keypress -- the open kicked it off
        body = "\n".join(w.display())
        assert ("Starting language server" in body) or ("LSP:" in body) \
            or ("Metals:" in body), \
            "opening a .scala did not start Metals on its own\n%s" % w.text()
        assert w.alive(), "wpe died during the eager Metals start"
    finally:
        w.close()


@needs("metals", "scala-cli")
def test_code_action_resolve_named_arguments(tmp_path):
    """#214 + #215 end to end, BY KEYBOARD: Metals delivers 'Convert to named
    arguments' UNRESOLVED (only a `data` field), so xwpe must run a
    codeAction/resolve round-trip to fetch the edit.  We land on the call, open the
    picker (Alt-Q A), arrow-navigate to that action, and press Enter -- which (with
    the #215 fixes: CSI arrow decode + radio Enter=select+OK) selects it and applies
    it.  F2 saves; the positional call on disk must become a named-argument call.
    Verified on DISK -- the picker-close relayout makes the headless screen
    unreliable; see tests/docs/picker-keyboard-investigation.md.  Needs a real
    Metals."""
    (tmp_path / "project.scala").write_text("//> using jvm temurin:21\n")
    w = _Wpe(str(tmp_path), [("Demo.scala",
        "object Demo:\n"
        "  def main(args: Array[String]): Unit =\n"
        "    println(increment(41))\n"
        "  def increment(value: Int): Int = value + 1\n")])
    try:
        w.key("\033q", delay=0.4)
        w.key("e", delay=150.0)                 # start Metals + index (cold)
        w.drain(5.0)
        assert w.alive(), "wpe died starting Metals"
        w.key("\033s", delay=0.6)               # Find -> land on the call
        w.key("f", delay=0.6)
        for ch in "increment":
            w.key(ch, delay=0.05)
        w.key("\r", delay=1.2)
        w.key("\033q", delay=0.4)
        w.key("a", delay=7.0)                   # Alt-Q A: code actions -> picker
        rows = w.display()
        first = next((i for i, l in enumerate(rows)
                      if any(k in l for k in ("Convert", "Extract", "Rewrite"))), None)
        named = next((i for i, l in enumerate(rows) if "named arguments" in l), None)
        assert first is not None and named is not None, \
            "Metals did not offer the unresolved 'named arguments' refactor\n%s" \
            % w.text()
        for _ in range(named - first):
            w.key("\033[B", delay=0.3)          # arrow-navigate to the action
        w.key("\r", delay=5.0)                  # Enter: select + apply (resolve)
        w.drain(1.0)
        saved = w.saved_text("Demo.scala", delay=1.5)   # F2: save the result
        assert "= increment(41)" in saved, \
            "named-arguments refactor (keyboard, resolve path) not applied:\n%s" \
            % saved
        # #216: the refactor must be a SINGLE Undo (Ctrl-U) and Redo-able (Ctrl-R).
        w.key("\x15", delay=1.0)                # Ctrl-U: undo the code action
        undone = w.saved_text("Demo.scala", delay=1.5)  # F2: save
        assert "= increment(41)" not in undone and "increment(41)" in undone, \
            "Ctrl-U did not undo the code action back to the positional call:\n%s" \
            % undone
        w.key("\x12", delay=1.0)                # Ctrl-R: redo
        redone = w.saved_text("Demo.scala", delay=1.5)  # F2: save
        assert "= increment(41)" in redone, \
            "Ctrl-R did not redo the code action:\n%s" % redone
    finally:
        w.close()


# What Metals says on the Messages window when its index is built, and how long a
# cold start may take; the answer to a definition request has its own bound.
METALS_INDEXED = "Language server ready."
METALS_INDEX_S = 400
METALS_ANSWER_S = 150
# A cold Metals takes minutes to start on a loaded machine: the row's clock.
METALS_ROW_S = 700
# The words in the title of a window that holds a library's source: Metals
# extracts it from the library's sources jar, under .metals/readonly.
LIBRARY_TITLE_WORDS = ("sources.jar", ".metals/readonly")


def _library_window_is_up(w):
    """True once a window of a library's source (a sources jar, or the folder
    Metals extracts it to) is on the screen."""
    shown = "\n".join(w.display())
    return any(words in shown for words in LIBRARY_TITLE_WORDS)


@needs("metals", "scala-cli")
@pytest.mark.wpe_row_budget(METALS_ROW_S)
def test_definition_into_library_source(tmp_path):
    """#213: go-to-definition (Alt-Q D) on a stdlib symbol jumps INTO the library
    source.  Metals extracts those under .metals/readonly (0444), so the window
    opens READ-ONLY (typing is rejected) and xwpe must NOT boot a second server
    for that cache dir -- an Alt-Q action inside the source is refused, pointing
    back to the project window.  Needs a real Metals."""
    (tmp_path / "project.scala").write_text("//> using jvm temurin:21\n")
    w = _Wpe(str(tmp_path), [("Demo.scala",
        "object Demo:\n"
        "  def main(args: Array[String]): Unit =\n"
        "    println(\"hi\")\n")])
    try:
        w.key("\033q", delay=0.4)
        w.key("e", delay=0.4)                   # start Metals + index
        assert wait_until(w, lambda: METALS_INDEXED in "\n".join(w.display()),
                          tmo=METALS_INDEX_S, what="Metals to finish indexing"), w.text()
        assert w.alive(), "wpe died starting Metals"
        w.key("\033s", delay=0.6)               # Find println
        w.key("f", delay=0.6)
        for ch in "println":
            w.key(ch, delay=0.05)
        w.key("\r", delay=1.2)
        w.key("\033q", delay=0.4)
        w.key("d", delay=0.2)                    # Alt-Q D: go to definition
        # Metals answers when it has the answer (5 s on a quiet machine): the
        # row waits for the library window, whose title names the sources.
        assert wait_until(w, lambda: _library_window_is_up(w), tmo=METALS_ANSWER_S,
                          what="the library source to open"), \
            "go-to-def did not land in a stdlib source:\n%s" % w.text()
        body = w.text()
        assert ("def " in body or "package scala" in body), \
            "go-to-def did not land in a stdlib source:\n%s" % body
        # the extracted source is 0444 -> the window is read-only: typing rejected
        before = "\n".join(w.display()[2:18])
        w.key("ZZZMUTATE", delay=0.6)
        after = "\n".join(w.display()[2:18])
        assert before == after, \
            "the library-source window is editable (should be read-only):\n%s" \
            % after
        # an Alt-Q action inside the readonly source must be refused, NOT spawn a
        # second Metals rooted in the cache dir.
        w.key("\033q", delay=0.4)
        w.key("d", delay=0.2)
        assert wait_until(w, lambda: "library source" in w.text() or "project window" in w.text(),
                          tmo=METALS_ANSWER_S, what="the refusal inside the library source"), \
            "Alt-Q inside a readonly library source was not refused:\n%s" % w.text()
        assert w.alive(), "wpe died navigating into a library source"
    finally:
        w.close()


def test_prefix_and_bar_letters_inside_the_action_dropdown(tmp_path):
    """The Alt-Q dropdown hangs from no bar menu: its rows advertise "Alt-Q
    <letter>", a prefix and a letter, so the Alt form of a row letter is no
    shortcut there.  A second Alt-Q, or Alt-G (the letter of an action row),
    leaves the one dropdown as it is instead of running that row; Alt-F opens
    the File menu, as it does from the Alt-A menu; Esc closes the dropdown
    and the editor is alive."""
    w = _Wpe(str(tmp_path), [("Demo.scala", "object Demo\n")])
    try:
        pos = w.find("Metals")
        assert pos, "no 'Metals' entry on the bar\n%s" % w.text()
        w.click(pos[0] + 1, pos[1])
        assert "Outgoing calls" in w.text(), "the dropdown did not open\n%s" % w.text()
        w.key("\033g", delay=0.6)                 # Alt-G: the letter of "Outgoing calls"
        after_alt_g = w.text()
        w.key("\033q", delay=0.6)                 # Alt-Q: the prefix itself
        after_alt_q = w.text()
        w.key("\033f", delay=0.6)                 # Alt-F: a bar menu's letter
        after_alt_f = w.text()
        w.key(ESC, delay=0.4)
        assert "Outgoing calls" in after_alt_g, \
            "Alt-G inside the dropdown ran a row or closed it\n%s" % after_alt_g
        assert "Outgoing calls" in after_alt_q, \
            "a second Alt-Q did not leave the dropdown as it was\n%s" % after_alt_q
        assert "File-Manager" in after_alt_f, \
            "Alt-F from the dropdown did not open the File menu\n%s" % after_alt_f
        assert w.alive(), "wpe died in the dropdown"
    finally:
        w.close()
