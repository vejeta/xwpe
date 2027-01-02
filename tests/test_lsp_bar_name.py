"""The bar at the foot of a Python window names the server that answers for the file.

Python has two servers, pyright and then pylsp.  Here pyright is installed while the editor runs with pylsp: a file
opened from then on is named with pyright, and the file pylsp already works on keeps the name pylsp.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_lsp_bar_name.py
"""
import os
import sys

import pytest

pytest.importorskip("pyte")

from wpe_driver import WpeSession, wait_screen, wait_until  # noqa: E402

ALT_Q = "\033q"
ALT_WINDOW = "\033%d"
F3 = "\033OR"                     # File Manager
SEEN_S = 10
COLS = 120                        # the bar has room for the whole name
TOOLS = ("sh", "env")
ANSWERS = "Language server ready."


def _screen(w):
    return "\n".join(w.display(drain=0))


SERVER = """#!%s -I
import json, sys
while True:
    length = 0
    while True:
        line = sys.stdin.buffer.readline()
        if not line:
            sys.exit(0)
        if not line.strip():
            break
        if line.lower().startswith(b"content-length:"):
            length = int(line.split(b":")[1])
    asked = json.loads(sys.stdin.buffer.read(length))
    if asked.get("method") == "initialized":
        with open(%r, "a") as started:
            started.write(%r + "\\n")
    if "id" in asked and "method" in asked:
        result = {"capabilities": {"textDocumentSync": 1}} if asked["method"] == "initialize" else None
        answer = json.dumps({"jsonrpc": "2.0", "id": asked["id"], "result": result}).encode()
        sys.stdout.buffer.write(b"Content-Length: %%d\\r\\n\\r\\n" %% len(answer) + answer)
        sys.stdout.buffer.flush()
"""


def _install(tmp_path, server):
    """A stand-in on PATH that notes its start and answers every request with nothing: its session stays under way."""
    program = tmp_path / "onlybin" / server
    program.write_text(SERVER % (sys.executable, str(tmp_path / "started"), server))
    program.chmod(0o755)


def _session_with_pylsp(tmp_path):
    (tmp_path / "onlybin").mkdir()
    for name in TOOLS:
        os.symlink("/usr/bin/" + name, str(tmp_path / "onlybin" / name))
    _install(tmp_path, "pylsp")
    (tmp_path / "b.py").write_text("y = 1\n")
    return WpeSession(str(tmp_path), "x = 1\n", filename="a.py", cols=COLS,
                      env_extra={"PATH": str(tmp_path / "onlybin")})


def _bar_names(w, server):
    return wait_until(w, lambda: "Alt-Q ? %s " % server in w.display(drain=0)[-1], SEEN_S,
                      what="%s on the bar" % server)


def _open_b(w, tmp_path):
    w.key(F3, delay=1)
    w.key(str(tmp_path / "b.py"), delay=0.3)
    w.key("\r", delay=0.5)


def test_a_file_opened_after_the_server_was_installed_is_named_with_it(tmp_path):
    with _session_with_pylsp(tmp_path) as w:
        assert _bar_names(w, "pylsp"), _screen(w)
        _install(tmp_path, "pyright-langserver")
        _open_b(w, tmp_path)
        assert _bar_names(w, "pyright"), _screen(w)


def test_the_file_a_server_works_on_keeps_that_servers_name(tmp_path):
    """pylsp works on a.py: the bar named pyright there, though pylsp went on answering."""
    with _session_with_pylsp(tmp_path) as w:
        w.key(ALT_Q, delay=0.4)
        w.key("e", delay=0.5)
        assert wait_until(w, (tmp_path / "started").exists, SEEN_S, what="pylsp's start"), _screen(w)
        _install(tmp_path, "pyright-langserver")
        w.key(ALT_Q, delay=0.4)
        w.key("e", delay=0.5)
        assert wait_screen(w, ANSWERS, SEEN_S), _screen(w)
        w.resize(COLS + 2, 24)
        assert _bar_names(w, "pylsp"), _screen(w)
        _open_b(w, tmp_path)
        assert _bar_names(w, "pyright"), _screen(w)
        w.key(ALT_WINDOW % 1, delay=0.5)
        assert _bar_names(w, "pylsp"), _screen(w)
        assert (tmp_path / "started").read_text().split() == ["pylsp"]
