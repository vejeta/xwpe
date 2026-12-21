"""What the editor writes by itself never paints over the window in front.

Metals pushes its Doctor report again on every build event, and the editor
writes each new one into the "Metals Doctor" window, which stays behind the
file the user works in.  A window written to while it is behind another is
drawn at once, but never over the windows in front of it, or the user sees
the Doctor's text inside the frame of the file, as if the file had been
replaced (seen with Metals after a format: the buffer held the formatted
file, the screen showed the report).  The same holds for the problem marks
and semantic colours of a file the user has put behind another window, for
Messages (a server's status, a build's output, the debugged program's
output) and the assistant's pane under a zoomed window, and the caret stays
in the window in front.

A stand-in `clangd` on PATH plays the server, in the order Metals uses:
asked for a format it pushes the first Doctor (the window opens, the file
comes back to the front), then answers; told the formatted text (didChange)
it pushes a second, different Doctor and then a status line.  In the other
mode it keeps the format or the colours until the test writes to its
release pipe, then publishes one error for the file or answers the colours.
A stand-in `gcc` waits on a pipe of the test between its two lines.  Each
row waits for the line or the trace the editor writes after the event it
judges, and for a key that runs after it, never for a time.
"""
import errno
import os
import sys

import pytest

import gui_owner
from build_config import requires
from host_tools import require
from wpe_driver import (ALT, FRAME_BOTTOM_LEFT, FRAME_TOP_LEFT,
                        FRAME_TOP_RIGHT, WpeSession, wait_screen, wait_until)

ALT_Q = "\033q"                   # the language-server prefix
ALT_1 = "\0331"                   # bring window 1 to the front
FILENAME = "a.c"
SEED = ("int add(int a,int b)\n"
        "{\n"
        "  return a+b;\n"
        "}\n")
FORMATTED = ("int add(int a, int b)\n"
             "{\n"
             "  return a + b;\n"
             "}\n")
FORMATTED_LINE = "  return a + b;"
SOURCE_MARK = "int add("
OTHER_FILE = "notes.txt"
OTHER_TEXT = "".join("OTHERNOTES line %d\n" % i for i in range(30))
DOCTOR_ONE = "DOCTORONE"
DOCTOR_TWO = "DOCTORTWO"
DOCTOR_TWO_ROWS = 30              # more rows than the window shows
DONE_STATUS = "DOCTORDONE"
ONE_ERROR = "LSP: 1 error(s), 0 warning(s)."
SERVER_READY = "Language server ready"
RELEASE = "lsp-stub.release"
RELEASE_LINE = b"go\n"
RELEASE_ERROR = "error"           # the release publishes one error for a.c
RELEASE_COLOURS = "colours"       # the release answers the held colours
COLOURS_DONE = "COLOURSDONE"      # the status line after the colours
HIDDEN_STATUS = "HIDDENSTATUS"    # the status line sent before a hover
HOVER_TEXT = "HOVERTEXT"
ALT_Z = "\033z"                   # zoom the window in front
ALT_W = "\033w"                   # the Window menu
WIN_TILE = "t"
DOWN = "\033[B"
UI_TRACE = "ui.trace"
START_S = 20                      # the stand-in answers initialize at once
SAID_S = 10

# The stand-in server.  The handshake, the first (empty) diagnostics, a
# format, the didChange that follows it and the release pipe matter here;
# every other request is answered with null.  Messages are split from raw
# reads, so select() never waits while one sits in a read buffer.
FAKE_SERVER = r'''#!%(python)s -I
import json, os, select, sys
out = sys.stdout.buffer
release_path = %(release)r
os.mkfifo(release_path)
release_fd = os.open(release_path, os.O_RDWR | os.O_NONBLOCK)

def send(obj):
    body = json.dumps(obj).encode()
    out.write(b"Content-Length: %%d\r\n\r\n" %% len(body) + body)
    out.flush()

pending = b""

def messages():
    global pending
    found = []
    while True:
        head, sep, rest = pending.partition(b"\r\n\r\n")
        if not sep:
            return found
        length = 0
        for line in head.split(b"\r\n"):
            if line.lower().startswith(b"content-length:"):
                length = int(line.split(b":")[1])
        if len(rest) < length:
            return found
        found.append(json.loads(rest[:length]))
        pending = rest[length:]

def doctor(html):
    send({"jsonrpc": "2.0", "method": "metals/executeClientCommand",
          "params": {"command": "metals-doctor-run", "arguments": [html]}})

def diagnostics(uri, found):
    send({"jsonrpc": "2.0", "method": "textDocument/publishDiagnostics",
          "params": {"uri": uri, "diagnostics": found}})

CAPS = {"textDocumentSync": 1, "documentFormattingProvider": True,
        "hoverProvider": True,
        "semanticTokensProvider": {
            "legend": {"tokenTypes": ["keyword"], "tokenModifiers": []},
            "full": True}}
ERROR = {"range": {"start": {"line": 2, "character": 2},
                   "end": {"line": 2, "character": 8}},
         "severity": 1, "message": "stand-in error"}
state = {"uri": "", "formatted": False}
HOLD = %(hold)r                   # keep a format, or the colours, until the release
ON_RELEASE = %(on_release)r       # "error" or "colours"
held = []

def status(text):
    send({"jsonrpc": "2.0", "method": "metals/status",
          "params": {"text": text, "show": True}})

def release():
    if ON_RELEASE == "error":
        diagnostics(state["uri"], [ERROR])
    for msg in held:
        result = None
        if msg["method"] == "textDocument/semanticTokens/full":
            result = {"data": [0, 0, 3, 0, 0]}
        send({"jsonrpc": "2.0", "id": msg["id"], "result": result})
    if ON_RELEASE == "colours":
        status(%(colours_done)r)
    del held[:]

def take(msg):
    method = msg.get("method")
    if method == "exit":
        return False
    if method in ("textDocument/formatting",
                  "textDocument/semanticTokens/full") and HOLD:
        held.append(msg)
    elif method == "textDocument/hover":
        # a status line first, then the answer the user waits for
        status(%(hidden)r)
        send({"jsonrpc": "2.0", "id": msg["id"], "result": {
            "contents": {"kind": "plaintext", "value": %(hover)r}}})
    elif method == "textDocument/formatting":
        doctor("<h1>%(one)s</h1><p>first report</p>")
        send({"jsonrpc": "2.0", "id": msg["id"], "result": [
            {"range": {"start": {"line": 0, "character": 0},
                       "end": {"line": 4, "character": 0}},
             "newText": %(formatted)r}]})
        state["formatted"] = True
    elif "id" in msg and method is not None:
        result = {"capabilities": CAPS} if method == "initialize" else None
        send({"jsonrpc": "2.0", "id": msg["id"], "result": result})
    elif method == "textDocument/didOpen" and not state["uri"]:
        # the first diagnostics: the editor says the server is ready; the
        # error of a release is for this first file, a.c
        state["uri"] = msg["params"]["textDocument"]["uri"]
        diagnostics(state["uri"], [])
    elif method == "textDocument/didChange" and state["formatted"]:
        state["formatted"] = False
        doctor("<h1>%(two)s</h1>" +
               "".join("<p>%(two)s row %%d</p>" %% i for i in range(%(rows)d)))
        status(%(done)r)
    return True

going = True
while going:
    ready, _, _ = select.select([0, release_fd], [], [])
    if release_fd in ready:
        os.read(release_fd, 64)
        release()
        continue
    data = os.read(0, 65536)
    if not data:
        break
    pending += data
    for msg in messages():
        going = going and take(msg)
'''


def install_server(tmp_path, hold=False, on_release=RELEASE_ERROR):
    """The stand-in clangd, first on the editor's PATH; with @hold it keeps
    a format or the colours until the release, and @on_release says what
    the release sends besides the held answers."""
    bindir = tmp_path / "bin"
    bindir.mkdir()
    server = bindir / "clangd"
    server.write_text(FAKE_SERVER % {
        "python": sys.executable, "one": DOCTOR_ONE, "two": DOCTOR_TWO,
        "rows": DOCTOR_TWO_ROWS, "formatted": FORMATTED, "done": DONE_STATUS,
        "release": str(tmp_path / RELEASE), "hold": hold,
        "on_release": on_release, "colours_done": COLOURS_DONE,
        "hidden": HIDDEN_STATUS, "hover": HOVER_TEXT})
    server.chmod(0o755)
    # the trace names each covered paint, for a red to be read
    return {"PATH": "%s:%s" % (bindir, os.environ.get("PATH", "")),
            "XWPE_UI_TRACE": str(tmp_path / UI_TRACE)}


def release_the_server(tmp_path):
    """Let the stand-in publish its error."""
    fd = os.open(str(tmp_path / RELEASE), os.O_WRONLY | os.O_NONBLOCK)
    try:
        os.write(fd, RELEASE_LINE)
    finally:
        os.close(fd)


def screen(w):
    return "\n".join(w.display(drain=0))


def front_window_rows(w, title):
    """The rows of the window titled @title, from its title row to its
    bottom frame."""
    rows = w.display(drain=0)
    top = next(i for i, r in enumerate(rows) if " %s " % title in r)
    bottom = next(i for i in range(top + 1, len(rows))
                  if rows[i].startswith(FRAME_BOTTOM_LEFT))
    return "\n".join(rows[top:bottom + 1])


def window_box(w, title):
    """The frame of the window titled @title: top and bottom rows, left and
    right columns."""
    rows = w.display(drain=0)
    name = " %s " % title
    top = next(i for i, r in enumerate(rows) if name in r)
    at = rows[top].index(name)
    left = rows[top].rfind(FRAME_TOP_LEFT, 0, at)
    right = rows[top].find(FRAME_TOP_RIGHT, at)
    bottom = next(i for i in range(top + 1, len(rows))
                  if rows[i][left:left + 1] == FRAME_BOTTOM_LEFT)
    return top, bottom, left, right


def caret_inside(w, title):
    """Is the terminal's caret on a text cell of the window titled @title?"""
    top, bottom, left, right = window_box(w, title)
    x, y = w.screen.cursor.x, w.screen.cursor.y
    return top < y < bottom and left < x < right


def caret_on_row(w, row):
    """Is the terminal's caret on screen row @row?"""
    return w.screen.cursor.y == row


def started(w):
    """Alt-Q E: the stand-in is up and its first diagnostics landed."""
    w.key(ALT_Q, "e")
    assert wait_screen(w, SERVER_READY, tmo=START_S), screen(w)


def test_a_doctor_pushed_behind_the_file_leaves_the_file_on_screen(tmp_path):
    """Alt-Q F on a.c while the server pushes a Doctor, then a second Doctor
    after the formatted text reached it: a.c stays in front showing its
    formatted lines, the second report is in its own window only, and the
    file saved is the formatted source.  On the base the second report is
    drawn over a.c's frame."""
    env = install_server(tmp_path)
    with WpeSession(str(tmp_path), SEED, filename=FILENAME,
                    env_extra=env) as w:
        started(w)
        w.key(ALT_Q, "f")
        assert wait_screen(w, "LSP: " + DONE_STATUS, tmo=SAID_S), \
            "the server's status after the second Doctor never came:\n%s" \
            % screen(w)
        assert w.alive(), "the editor died on the pushed reports"
        shown = front_window_rows(w, FILENAME)
        assert DOCTOR_TWO not in shown, \
            "the report behind the file was drawn over it:\n%s" % screen(w)
        assert FORMATTED_LINE in shown, \
            "the file in front does not show its formatted text:\n%s" \
            % screen(w)
        w.save()
    assert w.text() == FORMATTED, \
        "the file's buffer took text that is not its own edit"


def test_problem_marks_for_a_file_behind_another_stay_behind_it(tmp_path):
    """Alt-Q F on a.c, notes.txt brought in front while the server keeps
    the format, then the server publishes an error for a.c: the count
    reaches Messages and notes.txt keeps showing its own lines.  On the base
    a.c's text is drawn over notes.txt to show the mark."""
    (tmp_path / OTHER_FILE).write_text(OTHER_TEXT)
    env = install_server(tmp_path, hold=True)
    with WpeSession(str(tmp_path), SEED, filename=FILENAME,
                    args=(OTHER_FILE,), env_extra=env) as w:
        started(w)
        w.key(ALT_Q, "f")
        w.key(ALT_1)
        assert wait_screen(w, "OTHERNOTES line 0", tmo=SAID_S), screen(w)
        release_the_server(tmp_path)
        assert wait_screen(w, ONE_ERROR, tmo=SAID_S), \
            "the error count never reached Messages:\n%s" % screen(w)
        assert w.alive(), "the editor died on the published error"
        shown = front_window_rows(w, OTHER_FILE)
        assert SOURCE_MARK not in shown, \
            "a.c behind notes.txt was drawn over it:\n%s" % screen(w)


def test_semantic_colours_for_a_file_behind_another_stay_behind_it(tmp_path):
    """Alt-Q M on a.c, notes.txt brought in front while the server keeps
    the colours, then the server answers them and says a status line:
    notes.txt keeps showing its own lines once a Down key has run after
    the colours were taken.  On the base a.c is drawn over notes.txt to
    show its colours."""
    (tmp_path / OTHER_FILE).write_text(OTHER_TEXT)
    env = install_server(tmp_path, hold=True, on_release=RELEASE_COLOURS)
    with WpeSession(str(tmp_path), SEED, filename=FILENAME,
                    args=(OTHER_FILE,), env_extra=env) as w:
        started(w)
        w.key(ALT_Q, "m")
        w.key(ALT_1)
        assert wait_screen(w, "OTHERNOTES line 0", tmo=SAID_S), screen(w)
        release_the_server(tmp_path)
        assert wait_screen(w, "LSP: " + COLOURS_DONE, tmo=SAID_S), \
            "the server's status after the colours never came:\n%s" \
            % screen(w)
        top = window_box(w, OTHER_FILE)[0]
        w.key(DOWN)                # runs after the colours were taken
        assert wait_until(w, lambda: caret_on_row(w, top + 2), tmo=SAID_S,
                          what="the caret on notes.txt's second row"), \
            screen(w)
        assert w.alive(), "the editor died on the colours"
        shown = front_window_rows(w, OTHER_FILE)
        assert SOURCE_MARK not in shown, \
            "a.c behind notes.txt was drawn over it:\n%s" % screen(w)


def test_a_status_line_under_a_zoomed_file_stays_under_it(tmp_path):
    """a.c zoomed over Messages, then Alt-Q H: the server says a status
    line before its answer.  After the hover is closed and a Down key has
    run, the line is in Messages but not drawn over the zoomed a.c.  On the
    base Messages is drawn over the zoomed window."""
    env = install_server(tmp_path)
    with WpeSession(str(tmp_path), SEED, filename=FILENAME,
                    env_extra=env) as w:
        started(w)
        w.key(ALT_Z)
        assert wait_until(w, lambda: SERVER_READY not in screen(w),
                          tmo=SAID_S, what="a.c zoomed over Messages"), \
            screen(w)
        w.key(ALT_Q, "h")
        assert wait_screen(w, HOVER_TEXT, tmo=SAID_S), \
            "the hover never showed:\n%s" % screen(w)
        w.key("\033")
        top = window_box(w, FILENAME)[0]
        w.key(DOWN)                # runs after the status line was said
        assert wait_until(w, lambda: caret_on_row(w, top + 2), tmo=SAID_S,
                          what="the caret on a.c's second row"), screen(w)
        assert w.alive(), "the editor died on the status line"
        assert HIDDEN_STATUS not in screen(w), \
            "Messages under the zoomed a.c was drawn over it:\n%s" % screen(w)
        w.key(ALT_Z)
        assert wait_screen(w, "LSP: " + HIDDEN_STATUS, tmo=SAID_S), \
            "the status line is not in Messages:\n%s" % screen(w)


def test_problems_for_a_file_beside_another_leave_the_caret_in_front(
        tmp_path):
    """a.c and notes.txt tiled, notes.txt in front, then the server
    publishes an error for a.c: the count reaches Messages and the caret
    stays in notes.txt, where the next key goes.  On the base the caret is
    left in Messages."""
    (tmp_path / OTHER_FILE).write_text(OTHER_TEXT)
    env = install_server(tmp_path, hold=True)
    with WpeSession(str(tmp_path), SEED, filename=FILENAME,
                    args=(OTHER_FILE,), env_extra=env) as w:
        started(w)
        w.key(ALT_Q, "f")
        w.key(ALT_W, WIN_TILE)
        w.key(ALT_1)
        assert wait_until(w, lambda: caret_inside(w, OTHER_FILE),
                          tmo=SAID_S, what="notes.txt in front"), screen(w)
        release_the_server(tmp_path)
        assert wait_screen(w, ONE_ERROR, tmo=SAID_S), \
            "the error count never reached Messages:\n%s" % screen(w)
        assert w.alive(), "the editor died on the published error"
        assert caret_inside(w, OTHER_FILE), \
            "the caret left notes.txt (at column %d, row %d):\n%s" \
            % (w.screen.cursor.x, w.screen.cursor.y, screen(w))


# A stand-in compiler: it says one line, waits for the test, says the line
# the row judges, then keeps the build running until the editor ends it.
FAKE_COMPILER = """#!/bin/sh
echo %(start)s
cat %(gate)s >/dev/null
echo %(hidden)s
exec cat %(hold)s
"""
BUILD_START = "BUILDSTART"
BUILD_HIDDEN = "BUILDHIDDEN"
F9 = "\033[20~"                   # build the file
BUILD_GATE = "build.gate"
BUILD_HOLD = "build.hold"
WAITLINE_LAID = "waitline laid the build row="


def install_compiler(tmp_path):
    """The stand-in gcc, first on the editor's PATH, and its two pipes."""
    bindir = tmp_path / "bin"
    bindir.mkdir()
    for name in (BUILD_GATE, BUILD_HOLD):
        os.mkfifo(str(tmp_path / name))
    compiler = bindir / "gcc"
    compiler.write_text(FAKE_COMPILER % {
        "start": BUILD_START, "hidden": BUILD_HIDDEN,
        "gate": tmp_path / BUILD_GATE, "hold": tmp_path / BUILD_HOLD})
    compiler.chmod(0o755)
    return {"PATH": "%s:%s" % (bindir, os.environ.get("PATH", "")),
            "XWPE_UI_TRACE": str(tmp_path / UI_TRACE)}


def open_the_gate(tmp_path):
    """Let the stand-in compiler say its second line; False while it has
    not opened its end of the gate yet."""
    try:
        fd = os.open(str(tmp_path / BUILD_GATE), os.O_WRONLY | os.O_NONBLOCK)
    except OSError as err:
        if err.errno == errno.ENXIO:
            return False
        raise
    try:
        os.write(fd, RELEASE_LINE)
    finally:
        os.close(fd)
    return True


def build_rows_laid(tmp_path):
    """The Messages row the build's waiting line was last laid on: it moves
    down one row under each line the build says."""
    trace = tmp_path / UI_TRACE
    if not trace.exists():
        return -1
    rows = [int(line.rsplit("=", 1)[1])
            for line in trace.read_text(errors="replace").splitlines()
            if line.startswith(WAITLINE_LAID)]
    return max(rows, default=-1)


def test_build_output_under_a_zoomed_file_stays_under_it(tmp_path):
    """F9 on a.c, a.c zoomed over Messages while the compiler runs, then the
    compiler says a line: the line goes to Messages, which is drawn under
    the zoomed a.c and not over it.  On the base the build's line is drawn
    over the zoomed window."""
    env = install_compiler(tmp_path)
    with WpeSession(str(tmp_path), SEED, filename=FILENAME,
                    env_extra=env) as w:
        w.key(F9)
        assert wait_screen(w, BUILD_START, tmo=SAID_S), \
            "the build never started:\n%s" % screen(w)
        w.key(ALT_1)
        w.key(ALT_Z)
        # the build's waiting line ticks in Messages meanwhile
        assert wait_until(w, lambda: BUILD_START not in screen(w),
                          tmo=SAID_S, what="a.c zoomed over Messages"), \
            "Messages is still drawn over the zoomed a.c:\n%s" % screen(w)
        laid = build_rows_laid(tmp_path)
        assert wait_until(w, lambda: open_the_gate(tmp_path), tmo=SAID_S,
                          what="the compiler at its gate"), screen(w)
        assert wait_until(w, lambda: build_rows_laid(tmp_path) > laid,
                          tmo=SAID_S, what="the build's line in Messages"), \
            "the build's second line never reached Messages:\n%s" % screen(w)
        top = window_box(w, FILENAME)[0]
        w.key(DOWN)                # runs after the build's line was shown
        assert wait_until(w, lambda: caret_on_row(w, top + 2), tmo=SAID_S,
                          what="the caret on a.c's second row"), screen(w)
        assert w.alive(), "the editor died on the build's line"
        assert BUILD_HIDDEN not in screen(w), \
            "Messages under the zoomed a.c was drawn over it:\n%s" % screen(w)
        w.key(ALT_Z)
        assert wait_screen(w, BUILD_HIDDEN, tmo=SAID_S), \
            "the build's line is not in Messages:\n%s" % screen(w)


AI_QUESTION = "ASKEDQUESTION"
AI_REPLY = "AIREPLYHIDDEN"
AI_TRACE = "ai.trace"
AI_DONE = "chat done"
# The reply comes this late, so a.c can be zoomed while it is out; the row
# fails on its premise, not on the editor, if the reply came first.
AI_DELAY_MS = 3000


def ai_traced(tmp_path, needle):
    """Has the assistant's trace a line with @needle?"""
    trace = tmp_path / AI_TRACE
    return trace.exists() and needle in trace.read_text(errors="replace")


@requires("enable-ai")
def test_an_assistant_reply_under_a_zoomed_file_stays_under_it(tmp_path):
    """A question asked in the assistant's pane, then a.c brought in front
    and zoomed over the pane while the reply is out: the reply goes to the
    pane, which is drawn under the zoomed a.c and not over it.  On the base
    the pane is drawn over the zoomed window."""
    env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock",
           "XWPE_AI_MOCK_REPLY": AI_REPLY,
           "XWPE_AI_TRACE": str(tmp_path / AI_TRACE),
           **gui_owner.product_env("XWPE_AI_MOCK_DELAY_MS", AI_DELAY_MS)}
    with WpeSession(str(tmp_path), SEED, filename=FILENAME,
                    env_extra=env) as w:
        w.key(ALT.AI, "a")
        w.key(AI_QUESTION)
        assert wait_screen(w, AI_QUESTION, tmo=SAID_S), screen(w)
        w.key("\r")
        assert wait_until(w, lambda: ai_traced(tmp_path, "chat prompt="),
                          tmo=SAID_S, what="the question sent"), screen(w)
        w.key(ALT_1)
        w.key(ALT_Z)
        # the pane's waiting line ticks meanwhile
        assert wait_until(w, lambda: AI_QUESTION not in screen(w),
                          tmo=SAID_S, what="a.c zoomed over the pane"), \
            "the pane is still drawn over the zoomed a.c:\n%s" % screen(w)
        if ai_traced(tmp_path, AI_DONE):
            pytest.fail("premise: the reply came before a.c was zoomed")
        assert wait_until(w, lambda: ai_traced(tmp_path, AI_DONE),
                          tmo=SAID_S, what="the reply in the pane"), screen(w)
        top = window_box(w, FILENAME)[0]
        w.key(DOWN)                # runs after the reply was shown
        assert wait_until(w, lambda: caret_on_row(w, top + 2), tmo=SAID_S,
                          what="the caret on a.c's second row"), screen(w)
        assert w.alive(), "the editor died on the reply"
        assert AI_REPLY not in screen(w), \
            "the pane under the zoomed a.c was drawn over it:\n%s" % screen(w)
        w.key(ALT_Z)
        assert wait_screen(w, AI_REPLY, tmo=SAID_S), \
            "the reply is not in the pane:\n%s" % screen(w)


# Source lines are 1-based.
DEBUGGEE = ("#include <stdio.h>\n"
            "int main(void)\n"
            "{\n"
            "  int x = 3;\n"
            "  printf(\"PROGOUTPUT %d\\n\", x);\n"
            "  x = x + 1;\n"
            "  return x;\n"
            "}\n")
DEBUGGEE_BREAK = 4                # int x = 3;
DEBUGGEE_AFTER_PRINT = 6          # x = x + 1;
DEBUGGEE_OUTPUT = "PROGOUTPUT 3"
CTRL_G = "\x07"                   # the debugger's prefix
F8 = "\033[19~"                   # step over
DEBUG_START_S = 40                # build, start gdb, stop
STEP_S = 10


def mark_on(w, line):
    """Is the debugger's current-line mark on source line @line?"""
    return w.mark_line() == line


def test_program_output_under_a_zoomed_source_stays_under_it(tmp_path):
    """gdb stopped in p.c, p.c zoomed over Messages, then F8 over the
    printf: the program's line goes to Messages, which is drawn under the
    zoomed p.c and not over it, and the caret stays in p.c.  On the base
    Messages is drawn over the zoomed window."""
    require("gcc", "gdb")
    trace = {"XWPE_UI_TRACE": str(tmp_path / UI_TRACE)}
    with WpeSession(str(tmp_path), DEBUGGEE, filename="p.c",
                    wait=1.5, env_extra=trace) as w:
        for _ in range(DEBUGGEE_BREAK - 1):
            w.key(DOWN)
        w.key(CTRL_G, "b")
        w.key(CTRL_G, "r")
        assert wait_until(w, lambda: mark_on(w, DEBUGGEE_BREAK),
                          tmo=DEBUG_START_S, what="the stop"), screen(w)
        w.key(ALT_Z)
        w.key(F8)
        assert wait_until(w, lambda: mark_on(w, DEBUGGEE_BREAK + 1),
                          tmo=STEP_S, what="the step"), screen(w)
        w.key(F8)
        assert wait_until(w, lambda: mark_on(w, DEBUGGEE_AFTER_PRINT),
                          tmo=STEP_S, what="the step over the printf"), \
            screen(w)
        assert caret_inside(w, "p.c"), \
            "the caret left the zoomed p.c (at column %d, row %d):\n%s" \
            % (w.screen.cursor.x, w.screen.cursor.y, screen(w))
        top = window_box(w, "p.c")[0]
        w.key(DOWN)                # runs after the output was shown
        # the stop put the cursor on its line; Down takes it one further
        assert wait_until(w, lambda: caret_on_row(
                              w, top + DEBUGGEE_AFTER_PRINT + 1),
                          tmo=STEP_S, what="the caret on p.c's next row"), \
            screen(w)
        assert w.alive(), "the editor died on the program's output"
        assert DEBUGGEE_OUTPUT not in screen(w), \
            "Messages under the zoomed p.c was drawn over it:\n%s" % screen(w)
        w.key(ALT_Z)
        assert wait_screen(w, DEBUGGEE_OUTPUT, tmo=STEP_S), \
            "the program's line is not in Messages:\n%s" % screen(w)
