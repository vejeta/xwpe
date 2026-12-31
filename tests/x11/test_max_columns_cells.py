"""Max. Columns counts cells in xwpe (X11/Xft): twin of the first rows of
tests/test_max_columns_cells.py for wpe.

A line of accented letters and one of Asian text, each as wide as Max.
Columns, stands on one row and the next letter starts the second.  Down from
the start of the file goes to that second row, so where a letter typed there
lands in the saved bytes says where the row was cut.
"""
import pytest

WIDTH = 40
LINES = {"accents": "\u00e9" * WIDTH, "asian": "\u4e2d" * (WIDTH // 2)}
ROWS = [{"XWPE_TEST_SOURCE": full + "x\nlast\n",
         "XWPE_TEST_XWPERC": "[General]\nMaxColumn : %d\n" % WIDTH}
        for full in LINES.values()]


@pytest.mark.parametrize("xwpe", ROWS, indirect=True, ids=list(LINES))
def test_a_full_row_of_wide_text_ends_where_max_columns_says(xwpe):
    with open(xwpe.srcfile, "rb") as fh:
        full = fh.read().split(b"x\n")[0]
    xwpe.key("Down")
    xwpe.type("Z")
    xwpe.save()
    with open(xwpe.srcfile, "rb") as fh:
        assert fh.read() == full + b"Zx\nlast\n"
