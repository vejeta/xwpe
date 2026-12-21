"""A window's title counts a letter and its accent once.

The title is fitted to the cells its frame has (we_fit.c) and drawn a
character at a time (e_pr_text).  Both read a text by the shown-form rule,
which used to give a combining accent a cell of its own: the title of a file
named e<accent>.txt was drawn with a blank cell where the accent belonged,
one column wider than the same name written precomposed.

The rows read the cells the editor drew, from its own dump, and compare the
title with the oracle of tests/wpe_driver.py (fit_start, the fit the frame
asks for).  The same rows run on the graphical editors from
tests/x11/test_window_title_cluster.py and its Wayland twin.

Run: WPE_BIN=$PWD/wpe pytest tests/test_window_title_cluster.py
"""
import pytest

pytest.importorskip("pyte")

import wpe_driver as drv                              # noqa: E402
from edit_model.oracle import EditSession             # noqa: E402

SEED = b"int main(void) { return 0; }\n"
ACCENT = "\u0301"
NAME = "e" + ACCENT + ".txt"
WRITTEN = "\u00e9.txt"           # the same name, precomposed
ROOM_LESS_THAN_FRAME = 15


def _room(dump):
    """The cells of the top window's title room, from where its frame is."""
    view = dump.win.view
    return view[5] - view[3] - ROOM_LESS_THAN_FRAME


def _title_of(workdir, name):
    """(the title as the cells hold it, the column of its last cell, the
    dump) of a window on the file @name of @workdir."""
    with EditSession(workdir, SEED, filename=name) as s:
        dump = s.last
        cells = dump.screen_cells(dump.win.view[2])
        last = max(col for col, char in cells if char == "t")
        return dump.frame_title(dump.top), last, dump


# @scenario SC-window-title-cluster-01
def test_a_title_counts_an_accent_once(tmp_path):
    """The title of e<accent>.txt is the name with the accent on its letter:
    the cells the fit counts, and so the same last column as the same name
    written precomposed."""
    got, last, dump = _title_of(str(tmp_path), NAME)
    written, written_last, _ = _title_of(str(tmp_path), WRITTEN)
    want = drv.fit_start(NAME, _room(dump))
    assert got == want.text, "the cells hold %r, the fit gives %r" % (got, want.text)
    assert got == NAME, "the title lost the accent's letter: %r" % got
    assert want.cells == len(NAME) - 1, (
        "the fit counts %d cells for a name of %d code points" % (want.cells, len(NAME)))
    assert len(got) == len(written) + 1, (
        "the accent is not one code point of the title: %r against %r" % (got, written))
    assert last == written_last, (
        "the accent takes a cell of its own: the title ends at column %d, the "
        "same name precomposed at %d" % (last, written_last))
