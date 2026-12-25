"""The box that says why no model was listed is as wide as its words are drawn.

The reason is made of the server's address, and an address can hold letters with a combining accent.  The box
measured its rows by the characters of the bytes, so an accent counted as a cell of its own and the box was wider
than the words in it by one cell for each accent.  The words are drawn one cell for a letter and its accent, and
the box is as wide as that.

Run: WPE_BIN=$PWD/wpe pytest tests/test_ai_model_reason_cells.py
"""
import unicodedata

from build_config import requires
from test_ai_options import (CLOSE_HINT, _box_frame, _fake_ollama_server, _ollama_env, _open_model_box)
from wpe_driver import WpeSession

pytestmark = requires("enable-ai")

ACCENT = "e\u0301"                       # a letter and a combining accent: one cell
ACCENTED_WORDS = ACCENT * 24             # in the server's address: its path
SLACK = 3                                # the cells a box may keep beside its longest row, with its margins


def _cells(text):
    """The cells a screen line takes: a wide letter two, a mark none."""
    return sum(0 if unicodedata.combining(ch) else 2 if unicodedata.east_asian_width(ch) in "WF" else 1
               for ch in text)


# @scenario SC-ai-model-reason-cells
def test_the_reason_box_is_as_wide_as_its_longest_row_is_drawn(tmp_path):
    srv, port = _fake_ollama_server([])
    endpoint = "http://127.0.0.1:%d/%s" % (port, ACCENTED_WORDS)
    try:
        with WpeSession(str(tmp_path), "int main(void){return 0;}\n", env_extra=_ollama_env(endpoint, "")) as s:
            _, shown = _open_model_box(s, CLOSE_HINT)
    finally:
        srv.shutdown()
    top, bottom, left, right = _box_frame(shown, "Model", CLOSE_HINT)
    rows = [shown[y][left + 1:right] for y in range(top + 1, bottom)]
    longest = max(_cells(r.rstrip()) for r in rows)
    inner = _cells(shown[top + 1][left:right + 1]) - 2
    assert any(unicodedata.normalize("NFC", ACCENT) in r for r in rows), \
        "the reason does not carry the address:\n" + "\n".join(shown)
    assert inner - longest <= SLACK, \
        "the box is %d cells wide inside for rows of %d cells (an accent counted as a cell):\n%s" \
        % (inner, longest, "\n".join(shown))
