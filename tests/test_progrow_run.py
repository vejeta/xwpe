"""Run (Ctrl-F9): the program's unfinished line in Messages has one owner.

A program that prints "x = " and waits shows that half line as the last row
of its output.  A line another writer says meanwhile (here the language
server's, which ends while the program waits) lands on a row of its own above
it, and the program's next bytes go on at the end of the half line, as they
do under a debugger.  The text goes through the same byte step as the
debuggers': a long line is shown whole in rows, a tab is spaces, and the
colour escapes a program prints leave no stray characters.

A stand-in `clangd` on PATH plays the language server: it answers initialize
and leaves when the row creates the file `leave`.  The program waits at the
gate, so the row decides when each part is printed and nothing depends on a
clock.
"""
import os
import re
import stat
import sys

import program_gate
from wpe_driver import WpeSession, wait_until

ALT_Q = "\033q"                   # the language server prefix
CTRL_F9 = "\033[20;5~"            # Run
RUN_END_S = 40                    # compile, link, run and report
SERVER_START_S = 20
SAID_S = 15
RETURN_LINE = "Return-Code: 0"
SERVER_STOPPED = "Language server stopped"
STUB_ANSWERED = "answered"
STUB_LEAVE = "leave"
STUB_LOG = "stub.log"
LONG_RUN = 500                    # wider than any row of Messages
TALL = 50                         # rows of the screen: Messages shows it all

# Prints a half line, waits for the row, then ends the line.
SRC_HALF_LINE = r'''
#include <stdio.h>
#include <unistd.h>
int main(void)
{
    printf("x = ");
    fflush(stdout);
@@GATE@@
    printf("5\n");
    fflush(stdout);
    return 0;
}
'''

# One line wider than the window, with a mark at its end.
SRC_LONG_LINE = r'''
#include <stdio.h>
int main(void)
{
    int i;
    for (i = 0; i < %(n)d; i++)
        putchar('a');
    printf("ZEND\n");
    return 0;
}
''' % {"n": LONG_RUN}

# A tab between two words.
SRC_TAB = r'''
#include <stdio.h>
int main(void)
{
    printf("left\tright\n");
    return 0;
}
'''

# A colour escape around a word.
SRC_ESCAPE = r'''
#include <stdio.h>
int main(void)
{
    printf("\033[31mred\033[0m text\n");
    return 0;
}
'''

# A half line, and the program ends.
SRC_NO_LINE_END = r'''
#include <stdio.h>
int main(void)
{
    printf("partial");
    return 0;
}
'''

# A second line printed after the first ended with a backspace and a
# carriage return in it.
SRC_CONTROLS = r'''
#include <stdio.h>
int main(void)
{
    printf("abc\bX\r\n");
    printf("next\n");
    return 0;
}
'''

FAKE_CLANGD = r'''#!%(python)s -I
import json, os, select, sys, threading
here = %(dir)r
inp, out = sys.stdin.buffer, sys.stdout.buffer

def note(text):
    with open(os.path.join(here, %(log)r), "a") as fh:
        fh.write(text + "\n")

def leave_when_told():
    while not os.path.exists(os.path.join(here, %(leave)r)):
        select.select([], [], [], 0.05)
    os._exit(0)

def answer(rid, result):
    body = json.dumps({"jsonrpc": "2.0", "id": rid, "result": result}).encode()
    out.write(b"Content-Length: %%d\r\n\r\n" %% len(body) + body)
    out.flush()

def message():
    length = None
    while True:
        line = inp.readline()
        if not line:
            return None
        line = line.strip()
        if not line:
            break
        if line.lower().startswith(b"content-length:"):
            length = int(line.split(b":")[1])
    return json.loads(inp.read(length)) if length else {}

threading.Thread(target=leave_when_told, daemon=True).start()
first = message()
answer(first["id"], {"capabilities": {}})
note(%(answered)r)
while True:
    msg = message()
    if msg is None:
        break
    if "id" in msg and "method" in msg:
        answer(msg["id"], None)
'''


def _screen(w):
    return "\n".join(w.display(drain=0))


def _wait_for(w, predicate, timeout):
    """Read the editor until predicate() holds or the scaled timeout ends."""
    return wait_until(w, predicate, timeout) or predicate()


def _read(path):
    try:
        with open(path) as fh:
            return fh.read()
    except OSError:
        return ""


def _server_env(tmp_path):
    """A `clangd` on PATH that answers initialize and leaves on request."""
    bindir = tmp_path / "bin"
    bindir.mkdir()
    text = FAKE_CLANGD % {"python": sys.executable, "dir": str(tmp_path),
                          "log": STUB_LOG, "leave": STUB_LEAVE,
                          "answered": STUB_ANSWERED}
    path = bindir / "clangd"
    path.write_text(text)
    os.chmod(str(path), os.stat(str(path)).st_mode | stat.S_IXUSR)
    return {"PATH": "%s:%s" % (bindir, os.environ.get("PATH", "")),
            "XWPE_LSP_NO_EAGER": "1"}


def _start_the_server(w, tmp_path):
    """Alt-Q E starts the server; wait until it has answered initialize."""
    w.key(ALT_Q, delay=0.4)
    w.key("e", delay=0.1)
    return _wait_for(w, lambda: STUB_ANSWERED in
                     _read(str(tmp_path / STUB_LOG)), SERVER_START_S)


MESSAGES_TITLE = " Messages "


def _rows(w):
    """The rows of Messages, trailing blanks off: what lies below its title
    row, so the program's own source in the window above never matches."""
    rows = [row.rstrip() for row in w.display(drain=0)]
    for at, row in enumerate(rows):
        if MESSAGES_TITLE in row:
            return rows[at + 1:]
    return []


def _row_with(rows, text):
    """Index of the first row that holds @text, or -1."""
    for at, row in enumerate(rows):
        if text in row:
            return at
    return -1


def _run_and_wait(w):
    """Ctrl-F9 and wait for the program's end to be reported."""
    w.key(CTRL_F9, delay=0.5)
    assert _wait_for(w, lambda: RETURN_LINE in _screen(w), RUN_END_S), \
        "the program's end was not reported:\n%s" % _screen(w)


# @scenario SC-debug-144
def test_run_half_line_goes_on_after_a_language_server_line(tmp_path):
    """The program prints `x = `, the language server ends while it waits,
    then the program prints `5` and a line end: Messages holds the row
    `x = 5` whole and the server's line on a row of its own, never the half
    line cut off by the server's line.  The editor keeps a line said during
    the run until the run ends, so this row is green with and without the
    owner; it guards that rule, and goes red the day such a line is drawn
    into a running program's half line."""
    gate = program_gate.ProgramGate(tmp_path)
    env = _server_env(tmp_path)
    with WpeSession(str(tmp_path), gate.fill_markers(SRC_HALF_LINE, "c"),
                    filename="t.c", rows=TALL, wait=1.5, env_extra=env) as w:
        assert _start_the_server(w, tmp_path), \
            "Alt-Q E should start the server:\n%s" % _screen(w)
        w.key(CTRL_F9, delay=0.5)
        assert gate.arrived(w, 1, RUN_END_S), \
            "the program never reached the gate:\n%s" % _screen(w)
        assert _wait_for(w, lambda: "x = " in _screen(w), SAID_S), \
            "the half line was not shown:\n%s" % _screen(w)
        with open(str(tmp_path / STUB_LEAVE), "w"):
            pass
        gate.open(1)
        assert _wait_for(w, lambda: RETURN_LINE in _screen(w), RUN_END_S), \
            "the program's end was not reported:\n%s" % _screen(w)
        assert _wait_for(w, lambda: SERVER_STOPPED in _screen(w), SAID_S), \
            "the server's end was not said:\n%s" % _screen(w)
        rows = _rows(w)
        said = _row_with(rows, SERVER_STOPPED)
        line = _row_with(rows, "x = 5")
        assert line >= 0, "the program's line is not whole:\n%s" % _screen(w)
        assert said >= 0 and said != line, \
            "the server's line should be a row of its own:\n%s" % _screen(w)
        assert w.alive()


# @scenario SC-debug-145
def test_run_line_wider_than_messages_is_shown_whole_in_rows(tmp_path):
    """A program prints one line wider than a row of Messages: it goes on in
    rows, and its last word is on the screen, not cut off at the edge."""
    with WpeSession(str(tmp_path), SRC_LONG_LINE, filename="t.c",
                    wait=1.5) as w:
        _run_and_wait(w)
        rows = _rows(w)
        assert _row_with(rows, "ZEND") >= 0, \
            "the end of the long line is cut off:\n%s" % _screen(w)
        assert len([row for row in rows if re.search(r"a{10,}", row)]) >= 2, \
            "the long line is not in rows:\n%s" % _screen(w)


# @scenario SC-debug-146
def test_run_tab_in_the_program_text_keeps_the_words_apart(tmp_path):
    """A tab between two words is spaces: the words stay apart and nothing
    of the line is lost."""
    with WpeSession(str(tmp_path), SRC_TAB, filename="t.c", wait=1.5) as w:
        _run_and_wait(w)
        rows = _rows(w)
        at = _row_with(rows, "left")
        assert at >= 0, "the line is not shown:\n%s" % _screen(w)
        assert "right" in rows[at], \
            "the words are not on one row:\n%s" % _screen(w)
        assert "leftright" not in rows[at], \
            "the tab was dropped, the words run together:\n%s" % _screen(w)


# @scenario SC-debug-147
def test_run_colour_escape_in_the_program_text_leaves_no_stray_characters(
        tmp_path):
    """A program that colours a word shows the word only: no `[31m` and no
    `[0m` in the row."""
    with WpeSession(str(tmp_path), SRC_ESCAPE, filename="t.c", wait=1.5) as w:
        _run_and_wait(w)
        rows = _rows(w)
        at = _row_with(rows, "red")
        assert at >= 0, "the line is not shown:\n%s" % _screen(w)
        assert "red text" in rows[at], \
            "the word and its text are not one line:\n%s" % _screen(w)
        shown = "\n".join(rows)
        assert "[31m" not in shown and "[0m" not in shown, \
            "the escape left characters behind:\n%s" % _screen(w)


# @scenario SC-debug-148
def test_run_backspace_and_carriage_return_are_applied_not_shown(tmp_path):
    """`abc`, a backspace, `X`, then a carriage return and a line end: the
    row reads `abX`, and the next line follows on its own row."""
    with WpeSession(str(tmp_path), SRC_CONTROLS, filename="t.c",
                    wait=1.5) as w:
        _run_and_wait(w)
        rows = _rows(w)
        at = _row_with(rows, "abX")
        assert at >= 0, "the backspace was not applied:\n%s" % _screen(w)
        assert "abcX" not in "\n".join(rows)
        assert _row_with(rows, "next") > at, \
            "the next line is not below the first:\n%s" % _screen(w)


# @scenario SC-debug-149
def test_run_ending_in_a_half_line_keeps_it_and_ends_below_it(tmp_path):
    """A program that exits after `partial` with no line end: Messages holds
    the row `partial` and the end line on the row under it, nothing glued to
    it and no empty row between them."""
    with WpeSession(str(tmp_path), SRC_NO_LINE_END, filename="t.c",
                    rows=TALL, wait=1.5) as w:
        _run_and_wait(w)
        rows = _rows(w)
        at = _row_with(rows, "partial")
        assert at >= 0, "the half line is not shown:\n%s" % _screen(w)
        assert "End output" not in rows[at], \
            "the end line is glued to the half line:\n%s" % _screen(w)
        assert _row_with(rows, "--- End output ---") == at + 1, \
            "the end line is not right under the half line:\n%s" % _screen(w)
