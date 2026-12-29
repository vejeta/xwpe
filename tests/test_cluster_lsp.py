"""A language server's colour sits on a letter and its accent together.

A server counts the accent typed after a letter as a character of its own,
so its range can begin or end on the accent alone.  The letter and the
accent share one cell, and that cell takes the colour.

test_a_problem_on_the_accent_colours_its_letter
test_a_found_word_that_begins_on_the_accent_colours_its_letter

Run: WPE_BIN=$PWD/wpe pytest tests/test_cluster_lsp.py
"""
import test_lsp_positions as lsp

KIND = "N1"
# `e` and U+0301 inside a comment: the letter is unit 7, the accent unit 8.
MARKED = "    /* e\u0301 */ "
LETTER_UNIT = 7
ACCENT_UNIT = 8
LETTER_COL = lsp.FRAME + LETTER_UNIT


def _open(tmp_path, monkeypatch, diag=None, highlight_start=None):
    """A session over the two marked lines, with the stand-in's problem at
    units @diag of the last one."""
    monkeypatch.setitem(lsp.FIXTURES, KIND,
                        (MARKED + "int total = add(2, 3);",
                         MARKED + "return bad_symbol;"))
    answer = lsp.fake_config

    def config(*args, **kwargs):
        made = answer(*args, **kwargs)
        if diag is not None:
            made["diag"]["start"], made["diag"]["end"] = diag
        return made

    monkeypatch.setattr(lsp, "fake_config", config)
    return lsp.Session(tmp_path, KIND, highlight_start=highlight_start)


# @scenario SC-cluster-lsp-01
def test_a_problem_on_the_accent_colours_its_letter(tmp_path, monkeypatch):
    """A problem reported on the accent alone colours the cell that shows
    the letter with it, and not the cells beside it."""
    with _open(tmp_path, monkeypatch,
               diag=(ACCENT_UNIT, ACCENT_UNIT + 1)) as s:
        s.settle(2.0)
        lsp._painted_apart(s, lsp.TEXT_ROW + lsp.BAD_LINE, [LETTER_COL],
                           [LETTER_COL - 1, LETTER_COL + 1])


# @scenario SC-cluster-lsp-02
def test_a_found_word_that_begins_on_the_accent_colours_its_letter(
        tmp_path, monkeypatch):
    """Alt-Q U with an occurrence that begins on the accent paints the
    letter's cell like the cell after it."""
    with _open(tmp_path, monkeypatch, highlight_start=ACCENT_UNIT) as s:
        s.find("total")
        s.ask("u", "textDocument/documentHighlight")
        s.settle()
        row = lsp.TEXT_ROW + lsp.TOTAL_LINE
        lsp._painted_apart(s, row, [LETTER_COL, LETTER_COL + 1],
                           [LETTER_COL - 1])
