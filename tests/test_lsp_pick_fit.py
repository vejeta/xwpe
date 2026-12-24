"""The language server's pick lists fit a row to the cells the box has.

The workspace-symbol list shows each symbol, and a symbol can be long and
hold letters wider than one cell or built from a letter and a mark.  A row cut
by its bytes is cut inside a character, and a box sized by bytes is wider
than its rows.  A row is cut by cells, on a whole character, with the mark
of every other cut text, and the box is as wide as its widest row.

Run: WPE_BIN=$PWD/wpe pytest tests/test_lsp_pick_fit.py
"""
import re
import unicodedata

import pytest

import test_lsp_on_the_loop as L
from build_config import requires
from test_lsp_on_the_loop import (SAID_S, SEED, _asks, _end_the_stub, _release_the_stub, _screen,
                                  _server_env, _started, _wait_for)
from wpe_driver import WpeSession

pytestmark = requires("enable-ai")

PICKER_TITLE = "Workspace symbols"
WIDE = "\u65e5\u672c\u8a9e"                 # three letters of two cells each
ACCENT = "e\u0301"                         # a letter and a combining accent
CUT_MARK = "..."


def _cells(text):
    """The cells a screen line takes: a wide letter two, a mark none."""
    return sum(0 if unicodedata.combining(ch) else 2 if unicodedata.east_asian_width(ch) in "WF" else 1
               for ch in text)


def _picker_lines(screen_text):
    """The lines of the picker's box, from its title row down to its bottom
    border (the row that starts the frame's lower corner)."""
    lines = screen_text.split("\n")
    top = next(i for i, line in enumerate(lines) if PICKER_TITLE in line)
    box = []
    for line in lines[top:]:
        box.append(line)
        if line.lstrip("x ").startswith("m") and line.rstrip().endswith("j"):
            break
    return box


def _shown_picker(tmp_path, monkeypatch, label, labels=None):
    """The screen while the workspace-symbol picker lists @label, or @labels."""
    monkeypatch.setattr(L, "WSYM", label)
    monkeypatch.setattr(L, "WSYM_NAMES", labels)
    screen = ""
    try:
        with WpeSession(str(tmp_path), SEED, filename="a.c", wait=1.5,
                        env_extra=_server_env(tmp_path, ["workspace/symbol"])) as w:
            assert _started(w, tmp_path), _screen(w)
            assert _asks(w, tmp_path, "w", "workspace/symbol", True), _screen(w)
            _release_the_stub(tmp_path)
            assert _wait_for(w, lambda: PICKER_TITLE in _screen(w), SAID_S), _screen(w)
            screen = _screen(w)
            w.key("\033", delay=0.6)
    finally:
        _release_the_stub(tmp_path)
        _end_the_stub(tmp_path)
    return screen


@pytest.mark.parametrize("name", [WIDE * 30, "x" * 90], ids=["wide", "ascii"])
def test_a_symbol_longer_than_the_row_is_cut_on_a_whole_character(tmp_path, monkeypatch, name):
    """A label of 90 cells or more is cut to the row's cells and ends in the
    cut mark; no stray byte is drawn and the frame of the box stays straight."""
    screen = _shown_picker(tmp_path, monkeypatch, name)
    box = _picker_lines(screen)
    assert any(CUT_MARK in r for r in box), screen
    assert "\\x" not in screen and "\ufffd" not in screen, screen
    assert len({_cells(r.rstrip()) for r in box[1:-1]}) == 1, screen


NAMES = ["plain_function", "\u65e5" * 12, "\u672c" * 12, "\u8a9e" * 12]


@pytest.mark.xfail(strict=True, reason="the dialog engine counts a row's width by the bytes of its label "
                   "(e_opt_glyph_hit_width, we_opt.c), so e_opt_element_visible leaves out a row of wide "
                   "letters that the box, sized by cells, holds; the pass that counts by cells removes this mark")
def test_every_symbol_is_listed_with_its_mark_before_any_key(tmp_path, monkeypatch):
    """Four symbols, three of them of wide letters whose bytes are more than
    their cells: the list opens with all four rows, each with its radio mark,
    not the first row and empty ones (a row the width counted by bytes thinks
    does not fit is left out of the drawing)."""
    screen = _shown_picker(tmp_path, monkeypatch, NAMES[0], labels=NAMES)
    box = "\n".join(_picker_lines(screen))
    for name in NAMES:
        assert name in box, screen
    assert len(re.findall(r"\((?:\*| )\)", box)) == len(NAMES), screen
