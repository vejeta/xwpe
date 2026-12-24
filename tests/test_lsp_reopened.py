"""The server's problems are back when the file is opened again.

The user closes the window of the file the language server works on and opens
the file again.  The server still has the file and says nothing twice, so the
marks come from what it said before, and what it says later is drawn in the
new window.

Run: WPE_BIN=$PWD/wpe tests/.venv/bin/python -m pytest -q tests/test_lsp_reopened.py
"""
import json
import os

import pytest

pytest.importorskip("pyte")

import test_lsp_file_lines as lines  # noqa: E402
import test_lsp_positions as pos  # noqa: E402
from test_lsp_file_lines import ENTER, PROBLEM, Session, WIDE, WRAPPED, _alike, _cells  # noqa: E402

CTRL_W, F3 = "\x17", "\033OR"
OPEN_S = 15


def _closed_and_opened(s):
    s.w.key(CTRL_W, delay=0.6)
    s.wait(lambda: " demo.c " not in "\n".join(s.w.display(drain=0)), OPEN_S)
    _open(s)


def _open(s):
    s.w.key(F3, delay=0.6)
    s.w.key("demo.c", ENTER, delay=0.4)
    s.wait(lambda: " demo.c " in "\n".join(s.w.display(drain=0)), OPEN_S)


def _omega_is_marked(s):
    line = _cells(s, "omega =")
    return len(_alike(s, line[:5])) == 1 and not _alike(s, line[:5]) & _alike(s, line[5:])


@pytest.mark.parametrize("columns", [WIDE, WRAPPED], ids=["wide", "wrapped"])
def test_a_file_opened_again_shows_its_problems(tmp_path, columns):
    with Session(tmp_path / "s", columns, diag=PROBLEM) as s:
        s.find("w023 */ int")
        s.wait(lambda: _omega_is_marked(s))
        _closed_and_opened(s)
        s.find("w023 */ int")
        s.wait(lambda: _omega_is_marked(s))


# The stand-in says its problems after a change too, as a server does.
SAID_AT_OPEN = '        if method == "textDocument/didOpen":\n            doc["uri"] = uri(msg)\n'
SAID_AT_BOTH = ('        if method in ("textDocument/didOpen", "textDocument/didChange"):\n'
                '            doc["uri"] = uri(msg)\n')
SHORT = "int one = 1;\nint wrong = 2;\nint three = 3;\n"


def _painted(s, word):
    """The colours of @word where it stands on the screen."""
    return _alike(s, _cells(s, word))


def test_a_file_changed_while_it_was_closed_shows_the_problems_of_its_new_text(tmp_path, monkeypatch):
    """Another program put two lines in front meanwhile.  With no key pressed the server gets the new text and
    its problem is on the word it names now, and on nothing else."""
    assert SAID_AT_OPEN in lines.SERVER
    monkeypatch.setattr(lines, "SERVER", lines.SERVER.replace(SAID_AT_OPEN, SAID_AT_BOTH))
    problem = {"line": 1, "start": 4, "end": 9}
    with Session(tmp_path / "s", WIDE, seed=SHORT, diag=problem) as s:
        s.wait(lambda: not _painted(s, "wrong") & _painted(s, "three"))
        bad = _painted(s, "wrong")
        s.w.key(CTRL_W, delay=0.6)
        s.wait(lambda: " demo.c " not in "\n".join(s.w.display(drain=0)), OPEN_S)
        (s.folder / "demo.c").write_text("int new1 = 7;\nint new2 = 8;\n" + SHORT)
        config = s.folder / pos.FAKE_CONFIG
        config.write_text(json.dumps(dict(json.loads(config.read_text()), diag=dict(problem, line=3))))
        _open(s)
        s.wait(lambda: _painted(s, "wrong") == bad)
        assert not bad & (_painted(s, "new2") | _painted(s, "three")), pos._screen(s.w)
        assert s.said("SAID", "textDocument/didChange"), "the server was not told the new text"


# The stand-in answers the start only when the row has written to the pipe.
STARTS = '    if method == "initialize":\n        caps ='
STARTS_AT_THE_GATE = '    if method == "initialize":\n        open(os.path.join(here, "gate")).read()\n        caps ='


def test_a_file_closed_while_the_server_starts_is_opened_there_with_its_window(tmp_path, monkeypatch):
    """The server becomes ready while no window has the file, and he opens it after that, changed meanwhile: the
    server is told that the file is open, with the text he sees, before anything else is said of it."""
    assert STARTS in lines.SERVER
    monkeypatch.setattr(lines, "SERVER", lines.SERVER.replace(STARTS, STARTS_AT_THE_GATE))
    s = Session(tmp_path / "s", WIDE, seed=SHORT)
    os.mkfifo(s.folder / "gate")
    with s.w:
        s.w.key(lines.ALT_Q, "e", delay=0.4)
        s.w.key(CTRL_W, delay=0.6)
        s.wait(lambda: " demo.c " not in "\n".join(s.w.display(drain=0)), OPEN_S)
        (s.folder / "gate").write_text("go")
        s.wait(lambda: "NOTE initialized" in pos._log(s.folder))
        (s.folder / "demo.c").write_text("int new1 = 7;\n" + SHORT)
        _open(s)
        s.wait(lambda: "NOTE textDocument/didOpen" in pos._log(s.folder))
        s.ask("h", "textDocument/hover")
        said = s.said("SAID", "textDocument/didOpen", "textDocument/didChange")
        assert [m for m, _p in said] == ["textDocument/didOpen"], said
        assert said[0][1]["textDocument"]["text"] == "int new1 = 7;\n" + SHORT, said
