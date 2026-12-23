"""A language server's answer that comes late is judged by what is true.

The stand-in `clangd` on PATH keeps every hover, format and rename until the
test writes to its release pipe, so each row changes the editor's state
(brings another file in front, closes the window, types, moves the cursor)
while the answer is out, then releases it.  The editor writes its decision to
the UI trace (`lsp show kind=<n> ...`), and each row waits on that line,
never on a time.

An answer that changes the text (format, rename) is for its file: it is
applied even when another window is in front.  An answer that shows
something at the cursor (hover) is dropped when its window is no longer in
front, and the status row says that, not that the file changed.  A closed
window, a changed text and a moved cursor each have their own sentence.
"""
import os
import sys

import pytest

from wpe_driver import WpeSession, wait_screen, wait_until

ALT_Q = "\033q"                   # the language-server prefix
ALT_1 = "\0331"                   # bring window 1 to the front
ALT_2 = "\0332"                   # bring window 2 to the front
CTRL_W = "\x17"                   # close the window in front
CTRL_U = "\x15"                   # undo
ALT_W = "\033w"                   # the Window menu
MENU_TILE = "t"                   # its Tile item
DOWN = "\033[B"
ENTER = "\r"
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
RENAMED_LINE = "long add(int a,int b)"
OTHER_FILE = "notes.txt"
OTHER_TEXT = "".join("OTHERNOTES line %d\n" % i for i in range(30))
HOVER_TEXT = "HOVERTEXT"
SERVER_READY = "Language server ready"
RELEASE = "lsp-stub.release"
RELEASE_LINE = b"go\n"
UI_TRACE = "ui.trace"
START_S = 20
SAID_S = 10
KIND_HOVER = 1
KIND_FORMAT = 4
KIND_RENAME = 16
TYPED = "x"

# The stand-in server: the handshake and the first diagnostics at once;
# a hover, a format and a rename are kept until the release pipe is written,
# and every other request is answered with null.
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

CAPS = {"textDocumentSync": 1, "documentFormattingProvider": True,
        "hoverProvider": True, "renameProvider": True}
state = {"uri": ""}
HELD = ("textDocument/hover", "textDocument/formatting",
        "textDocument/rename")
held = []

def answer(msg):
    method = msg["method"]
    if method == "textDocument/hover":
        result = {"contents": {"kind": "plaintext", "value": %(hover)r}}
    elif method == "textDocument/formatting":
        result = [{"range": {"start": {"line": 0, "character": 0},
                             "end": {"line": 4, "character": 0}},
                   "newText": %(formatted)r}]
    else:
        result = {"changes": {state["uri"]: [
            {"range": {"start": {"line": 0, "character": 0},
                       "end": {"line": 0, "character": 3}},
             "newText": "long"}]}}
    send({"jsonrpc": "2.0", "id": msg["id"], "result": result})

def release():
    for msg in held:
        answer(msg)
    del held[:]

def take(msg):
    method = msg.get("method")
    if method == "exit":
        return False
    if method in HELD:
        held.append(msg)
    elif "id" in msg and method is not None:
        result = {"capabilities": CAPS} if method == "initialize" else None
        send({"jsonrpc": "2.0", "id": msg["id"], "result": result})
    elif method == "textDocument/didOpen" and not state["uri"]:
        state["uri"] = msg["params"]["textDocument"]["uri"]
        send({"jsonrpc": "2.0", "method": "textDocument/publishDiagnostics",
              "params": {"uri": state["uri"], "diagnostics": []}})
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


def install_server(tmp_path):
    """The stand-in clangd, first on the editor's PATH, and the UI trace."""
    bindir = tmp_path / "bin"
    bindir.mkdir()
    server = bindir / "clangd"
    server.write_text(FAKE_SERVER % {
        "python": sys.executable, "release": str(tmp_path / RELEASE),
        "hover": HOVER_TEXT, "formatted": FORMATTED})
    server.chmod(0o755)
    return {"PATH": "%s:%s" % (bindir, os.environ.get("PATH", "")),
            "XWPE_UI_TRACE": str(tmp_path / UI_TRACE)}


def release_the_server(tmp_path):
    """Let the stand-in answer what it kept."""
    fd = os.open(str(tmp_path / RELEASE), os.O_WRONLY | os.O_NONBLOCK)
    try:
        os.write(fd, RELEASE_LINE)
    finally:
        os.close(fd)


def ui_trace(tmp_path):
    try:
        with open(str(tmp_path / UI_TRACE), errors="replace") as f:
            return f.read()
    except OSError:
        return ""


def screen(w):
    return "\n".join(w.display(drain=0))


def wait_trace(w, tmp_path, needle):
    """Wait for @needle in the UI trace; True when it came."""
    return wait_until(w, lambda: needle in ui_trace(tmp_path), tmo=SAID_S,
                      what="the trace line %r" % needle)


def decided(kind):
    """The trace prefix of the editor's decision on an answer of @kind."""
    return "lsp show kind=%d" % kind


def an_answer_was_dropped(tmp_path):
    """Whether the editor dropped an answer of the server.  A long work's line
    also counts the keys it dropped, so only the decision's own line counts."""
    return any(line.startswith("lsp show kind=") and " dropped: " in line
               for line in ui_trace(tmp_path).splitlines())


def started(w):
    """Alt-Q E: the stand-in is up and its first diagnostics landed."""
    w.key(ALT_Q, "e")
    assert wait_screen(w, SERVER_READY, tmo=START_S), screen(w)


def session(tmp_path, two_files):
    """A session on a.c (and notes.txt with it), the stand-in installed."""
    env = install_server(tmp_path)
    if two_files:
        (tmp_path / OTHER_FILE).write_text(OTHER_TEXT)
        return WpeSession(str(tmp_path), SEED, filename=FILENAME,
                          args=(OTHER_FILE,), env_extra=env)
    return WpeSession(str(tmp_path), SEED, filename=FILENAME, env_extra=env)


def ask_then_cover(w, tmp_path, keys):
    """Ask with Alt-Q @keys on a.c, then bring notes.txt in front."""
    started(w)
    w.key(ALT_Q, *keys)
    w.key(ALT_1)
    assert wait_screen(w, "OTHERNOTES line 0", tmo=SAID_S), screen(w)


def test_a_format_for_a_file_behind_another_is_applied(tmp_path):
    """Alt-Q F on a.c, notes.txt brought in front, then the answer: it is
    applied to a.c (shown, not dropped) and a.c shows its formatted lines
    once it is brought back.  On the base it is dropped with 'the file
    changed' although a.c did not."""
    with session(tmp_path, True) as w:
        ask_then_cover(w, tmp_path, "f")
        release_the_server(tmp_path)
        assert wait_trace(w, tmp_path, decided(KIND_FORMAT)), \
            "the format was never decided:\n%s" % ui_trace(tmp_path)
        assert not an_answer_was_dropped(tmp_path), ui_trace(tmp_path)
        w.key(ALT_2)
        assert wait_screen(w, FORMATTED_LINE, tmo=SAID_S), \
            "a.c does not show its formatted text:\n%s" % screen(w)
        w.save()
    assert w.text() == FORMATTED


def test_a_rename_for_a_file_behind_another_is_applied(tmp_path):
    """Alt-Q N then Enter on a.c, notes.txt brought in front, then the
    answer: the rename is applied to a.c.  On the base it is dropped."""
    with session(tmp_path, True) as w:
        started(w)
        w.key(ALT_Q, "n")
        w.key(ENTER)
        w.key(ALT_1)
        assert wait_screen(w, "OTHERNOTES line 0", tmo=SAID_S), screen(w)
        release_the_server(tmp_path)
        assert wait_trace(w, tmp_path, decided(KIND_RENAME)), \
            "the rename was never decided:\n%s" % ui_trace(tmp_path)
        assert not an_answer_was_dropped(tmp_path), ui_trace(tmp_path)
        w.key(ALT_2)
        assert wait_screen(w, RENAMED_LINE, tmo=SAID_S), \
            "a.c does not show the renamed line:\n%s" % screen(w)


def test_a_hover_for_a_file_behind_another_says_so(tmp_path):
    """Alt-Q H on a.c, notes.txt brought in front, then the answer: no
    popup opens, the trace says 'behind' and the status row says the answer
    came after the user moved to another window, not that the file changed.
    On the base the row says the file changed."""
    with session(tmp_path, True) as w:
        ask_then_cover(w, tmp_path, "h")
        release_the_server(tmp_path)
        assert wait_trace(w, tmp_path, decided(KIND_HOVER) + " dropped: behind"), \
            "the hover was not dropped as behind:\n%s" % ui_trace(tmp_path)
        assert wait_screen(w, "moved to another window", tmo=SAID_S), \
            "the true reason was not said:\n%s" % screen(w)
        assert "after the file changed" not in screen(w), screen(w)
        assert HOVER_TEXT not in screen(w), screen(w)
        assert w.alive()


def test_an_answer_for_a_closed_window_says_it_was_closed(tmp_path):
    """Alt-Q H on a.c, a.c closed (Ctrl-W), then the answer: the trace says
    'closed' and the status row says the window was closed.  On the base the
    row says the file changed."""
    with session(tmp_path, True) as w:
        started(w)
        w.key(ALT_Q, "h")
        w.key(CTRL_W)
        assert wait_screen(w, "OTHERNOTES line 0", tmo=SAID_S), screen(w)
        release_the_server(tmp_path)
        assert wait_trace(w, tmp_path, decided(KIND_HOVER) + " dropped: closed"), \
            "the hover was not dropped as closed:\n%s" % ui_trace(tmp_path)
        assert wait_screen(w, "its window was closed", tmo=SAID_S), \
            "the true reason was not said:\n%s" % screen(w)
        assert "after the file changed" not in screen(w), screen(w)
        assert w.alive()


@pytest.mark.parametrize("keys,kind", [("h", KIND_HOVER), ("f", KIND_FORMAT)])
def test_an_answer_after_the_text_changed_says_the_file_changed(
        tmp_path, keys, kind):
    """Alt-Q H or F on a.c, a character typed, then the answer: the trace
    says 'changed' and the status row keeps its sentence about the file
    changing; a format is not applied.  On the base the trace has no such
    word."""
    with session(tmp_path, False) as w:
        started(w)
        w.key(ALT_Q, keys)
        w.key(TYPED)
        release_the_server(tmp_path)
        assert wait_trace(w, tmp_path, decided(kind) + " dropped: changed"), \
            "the answer was not dropped as changed:\n%s" % ui_trace(tmp_path)
        assert wait_screen(w, "after the file changed", tmo=SAID_S), \
            "the sentence about the change was not said:\n%s" % screen(w)
        assert FORMATTED_LINE not in screen(w), screen(w)
        assert w.alive()


def test_a_hover_after_the_cursor_moved_says_so(tmp_path):
    """Alt-Q H on a.c, the cursor moved down, then the answer: the trace
    says 'cursor' and the status row says the cursor moved, not that the
    file changed (the text is the text sent).  On the base the row says the
    file changed."""
    with session(tmp_path, False) as w:
        started(w)
        w.key(ALT_Q, "h")
        w.key(DOWN)
        release_the_server(tmp_path)
        assert wait_trace(w, tmp_path, decided(KIND_HOVER) + " dropped: cursor"), \
            "the hover was not dropped as moved:\n%s" % ui_trace(tmp_path)
        assert wait_screen(w, "moved the cursor", tmo=SAID_S), \
            "the true reason was not said:\n%s" % screen(w)
        assert "after the file changed" not in screen(w), screen(w)
        assert w.alive()


def caret(w):
    """Where the terminal's cursor is: (row, column)."""
    return (w.screen.cursor.y, w.screen.cursor.x)


def notes_rows(w):
    """The screen rows that show notes.txt's lines."""
    return [row for row in w.display(drain=0) if "OTHERNOTES line" in row]


def test_a_format_behind_shows_when_the_front_window_closes(tmp_path):
    """Alt-Q F on a.c, notes.txt brought in front over it, then the answer:
    notes.txt keeps its lines and the caret, and once notes.txt is closed
    a.c shows its formatted lines, marked changed; one Ctrl-U takes the
    whole format back in a.c.  On the base the close showed a.c's old
    lines (the picture kept under notes.txt) although a.c held the
    formatted text."""
    with session(tmp_path, True) as w:
        ask_then_cover(w, tmp_path, "f")
        front_rows = notes_rows(w)
        front_caret = caret(w)
        release_the_server(tmp_path)
        assert wait_trace(w, tmp_path, decided(KIND_FORMAT)), \
            "the format was never decided:\n%s" % ui_trace(tmp_path)
        assert notes_rows(w) == front_rows, screen(w)
        assert caret(w) == front_caret, screen(w)
        w.key(CTRL_W)
        assert wait_screen(w, FORMATTED_LINE, tmo=SAID_S), \
            "a.c shows its old lines after notes.txt closed:\n%s" % screen(w)
        assert "return a+b;" not in screen(w), screen(w)
        assert "A*" in screen(w), "a.c is not marked changed:\n%s" % screen(w)
        w.key(CTRL_U)
        assert wait_screen(w, "  return a+b;", tmo=SAID_S), \
            "one undo did not take the format back:\n%s" % screen(w)
        assert "a, int b" not in screen(w), screen(w)


def test_a_format_behind_a_tiled_window_shows_at_once(tmp_path):
    """The two files tiled side by side, Alt-Q F on a.c, notes.txt brought
    in front, then the answer: a.c shows its formatted lines at once while
    the caret stays in notes.txt."""
    with session(tmp_path, True) as w:
        started(w)
        w.key(ALT_W, MENU_TILE)
        w.key(ALT_2)
        w.key(ALT_Q, "f")
        w.key(ALT_1)
        assert wait_screen(w, "OTHERNOTES line 0", tmo=SAID_S), screen(w)
        assert "return a+b;" in screen(w), "a.c is not beside notes.txt:\n%s" \
            % screen(w)
        front_caret = caret(w)
        release_the_server(tmp_path)
        assert wait_trace(w, tmp_path, decided(KIND_FORMAT)), \
            "the format was never decided:\n%s" % ui_trace(tmp_path)
        assert wait_screen(w, "return a + b;", tmo=SAID_S), \
            "a.c beside notes.txt shows its old lines:\n%s" % screen(w)
        assert caret(w) == front_caret, screen(w)
