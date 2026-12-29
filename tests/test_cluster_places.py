"""A name with an accent typed after its letter looks the same everywhere.

The same text is shown twice, once with its accents precomposed and once with
each accent typed after its letter (as macOS writes the names of files).  The
two screens must hold the same letters in the same cells: in the assistant's
pane, in Messages, in Quick Open, in a window's title and its tab, on the
status line, in the debugger's Watches and in a hover box, also where the
right edge cuts or wraps the text.  Every text holds a wide letter and a
zero-width space too.

Run: WPE_BIN=$PWD/wpe pytest tests/test_cluster_places.py
"""
import unicodedata

import pytest

import test_debugger_busy_keys as busy
import test_debugger_integration as dbg
import test_lsp_on_the_loop as loop
from build_config import requires
from host_tools import needs
from wpe_driver import ALT, WpeSession, wait_screen

F2 = "\033OQ"
CTRL_P = "\x10"
NAME = "caf\u00e9\u4e2d\u200bz"          # precomposed, a wide letter, a zero-width space
MARK = "caf"                             # finds the rows that show the text
SHOW_S = 20
EDGE_STEPS = range(4)                    # moves the text over the edge a cell at a time
MANY = 40                                # names in one word: wider than any window
FORMS = ("NFC", "NFD")


def _screen(w):
    return "\n".join(w.display())


def _named_rows(w):
    """{row: its cells} for each row that shows the text, accents composed: a
    letter with its marks is one entry, a wide letter's second cell is empty."""
    w.display()
    rows = {}
    for y in range(w.screen.lines):
        cells = [unicodedata.normalize("NFC", w.screen.buffer[y][x].data)
                 for x in range(w.screen.columns)]
        if MARK in "".join(cells):
            rows[y] = cells
    return rows


def _both_forms(tmp_path, show):
    """What @show(folder, form) returns for the text in each of the forms."""
    seen = []
    for form in FORMS:
        folder = tmp_path / form
        folder.mkdir()
        seen.append(show(folder, lambda text, form=form: unicodedata.normalize(form, text)))
    return seen


def _same(seen):
    composed, typed = seen
    assert composed, "the premise: the text is on no row"
    assert sorted(composed) == sorted(typed), (sorted(composed), sorted(typed))
    for y, cells in composed.items():
        assert typed[y] == cells, "row %d\n%r\n%r" % (y, "".join(cells), "".join(typed[y]))


@requires("enable-ai")
@pytest.mark.parametrize("step", EDGE_STEPS)
def test_the_assistants_pane_wraps_both_forms_alike(tmp_path, step):
    def show(folder, form):
        reply = form("x" * step + NAME * MANY) + " and " + form(NAME) + " END"
        env = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_MOCK_REPLY": reply}
        with WpeSession(str(folder), "int x;\n", env_extra=env) as w:
            w.key(ALT.AI)
            w.key("a")
            w.key("hi")
            w.key("\r", delay=1.0)
            assert wait_screen(w, "END", SHOW_S), _screen(w)
            return _named_rows(w)
    _same(_both_forms(tmp_path, show))


@pytest.mark.parametrize("pad", [0, 10, 20, 30], ids=lambda n: "pad%d" % n)
def test_quick_open_lists_both_forms_alike(tmp_path, pad):
    def show(folder, form):
        name = "q" * pad + form(NAME) + "_end.txt"
        (folder / name).write_text("x\n")
        with WpeSession(str(folder), "int x;\n", env_extra={"XWPE_KEYS": "modern"}) as w:
            w.key(CTRL_P, delay=1.0)
            w.key("txt", delay=1.0)
            assert wait_screen(w, "_end" if pad == 0 else "qqq", SHOW_S), _screen(w)
            return _named_rows(w)
    _same(_both_forms(tmp_path, show))


@pytest.mark.parametrize("pad", [0, 55, 56, 57, 58], ids=lambda n: "pad%d" % n)
def test_a_window_title_and_the_status_line_show_both_forms_alike(tmp_path, pad):
    def show(folder, form):
        name = "q" * pad + form(NAME) + ".txt"
        with WpeSession(str(folder), "text\n", filename=name) as w:
            w.key("k", delay=0.3)
            w.key(F2, delay=0.8)
            return _named_rows(w)
    _same(_both_forms(tmp_path, show))


@needs("gcc")
@pytest.mark.parametrize("step", EDGE_STEPS)
def test_a_compilers_message_shows_both_forms_alike(tmp_path, step):
    def show(folder, form):
        # below the 80 bytes at which Max. Columns wraps a row
        # and in quotes: gcc warns about an unquoted name with a typed accent
        text = "#error \"%s\"\nint x;\n" % (form("y" * step + NAME) + " " + form(NAME) * 3)
        with WpeSession(str(folder), text, filename="t.c") as w:
            w.menu(ALT.RUN, "c", delay=1.0)
            assert wait_screen(w, "1 error", SHOW_S), _screen(w)
            return _named_rows(w)
    _same(_both_forms(tmp_path, show))


@needs("gcc", "gdb")
def test_a_watch_shows_both_forms_alike(tmp_path):
    def show(folder, form):
        watch = '"%s"' % form(NAME)
        w, _marker = busy._session(folder)
        with w:
            dbg._stop_on_a_breakpoint_at(w, busy.BREAK_LINE, dbg.START_TIMEOUT_S)
            dbg._add_watch(w, watch)
            assert wait_screen(w, MARK, SHOW_S), _screen(w)
            w.key("", delay=1.5)
            return _named_rows(w)
    _same(_both_forms(tmp_path, show))


@pytest.mark.parametrize("step", EDGE_STEPS)
def test_a_hover_box_shows_both_forms_alike(tmp_path, monkeypatch, step):
    def show(folder, form):
        text = form("y" * step + NAME) + " " + form(NAME) * MANY
        monkeypatch.setattr(loop, "HOVER_TEXT", text)
        try:
            with WpeSession(str(folder), loop.SEED, filename="a.c", wait=1.5,
                            env_extra=loop._server_env(folder, [])) as w:
                assert loop._started(w, folder), _screen(w)
                assert loop._ask(w, folder, "h", "textDocument/hover"), _screen(w)
                assert wait_screen(w, MARK, SHOW_S), _screen(w)
                return _named_rows(w)
        finally:
            loop._end_the_stub(folder)
    _same(_both_forms(tmp_path, show))
