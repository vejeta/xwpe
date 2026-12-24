"""X11 paste of a text another program copied, with its line breaks, byte for byte.

Lines copied in another program end with a line break.  The paste brought
them without the last break, so the last pasted line was joined to the line
the caret stood on.  Now the pasted text is in the file as it was copied
(CR LF as one break), the caret is behind it, and one Undo takes it out.
"""
import subprocess

import pytest
from host_tools import needs

from conftest import X_TOOL_S, xtool, xtool_env
from gui_owner import wait_for

pytestmark = needs("xclip")

BASE = "one two\nthree four\nfive\n"
BASE_NO_LAST_BREAK = "one two\nthree four\nfive"
TEXTS = {
    "one break": b"ABC\nDEF\n",
    "two breaks": b"ABC\nDEF\n\n",
    "only a break": b"\n",
    "crlf": b"ABC\r\nDEF\r\n",
    "no final break": b"ABC\nDEF",
}
PLACES = {                      # keys that put the caret there, and its byte in the base text
    "start of a line": (["Down", "Home"], len("one two\n")),
    "middle of a line": (["Right"] * 4, 4),
    "end of the text": (["ctrl+End"], None),
}
ROWS = [(t, p, base) for t in TEXTS for p in PLACES for base in (BASE, BASE_NO_LAST_BREAK)]
SOURCES = [({"XWPE_TEST_SOURCE": r[2]}, r) for r in ROWS]
TYPED = "z"                     # typed after the paste: it shows where the caret is


def _own_selection(text):
    subprocess.run(["xclip", "-selection", "clipboard"], input=text, env=xtool_env(), timeout=X_TOOL_S)
    wait_for(lambda: xtool(["xclip", "-selection", "clipboard", "-o"]).stdout == text,
             "the other program to own the selection", 10.0)


def _saved(xwpe):
    xwpe.save()
    with open(xwpe.srcfile, "rb") as fh:
        return fh.read().decode()


def _caret_byte(place, base):
    keys, byte = PLACES[place]
    return byte if byte is not None else len(base.rstrip("\n"))


@pytest.mark.parametrize("xwpe,row", SOURCES, indirect=["xwpe"], ids=lambda v: v if isinstance(v, str) else None)
def test_a_pasted_text_is_in_the_file_byte_for_byte_with_the_caret_behind_it(xwpe, row):
    name, place, base = row
    text = TEXTS[name]
    _own_selection(text)
    for key in PLACES[place][0]:
        xwpe.key(key)
    xwpe.key("ctrl+v")
    xwpe.key(TYPED)
    at = _caret_byte(place, base)
    want = base[:at] + text.decode().replace("\r\n", "\n") + TYPED + base[at:]
    got = _saved(xwpe)
    assert got in (want, want + "\n"), "pasted %r at %s of %r: the file holds %r, not %r" % (
        text, place, base, got, want)


@pytest.mark.parametrize("xwpe", [{"XWPE_TEST_SOURCE": BASE}], indirect=True)
def test_shift_insert_pastes_the_last_break_too(xwpe):
    _own_selection(b"ABC\nDEF\n")
    xwpe.key("Down")
    xwpe.key("Home")
    xwpe.key("shift+Insert")
    xwpe.key(TYPED)
    assert _saved(xwpe) == "one two\nABC\nDEF\nzthree four\nfive\n"


@pytest.mark.parametrize("xwpe", [{"XWPE_TEST_SOURCE": BASE}], indirect=True)
def test_one_undo_takes_a_pasted_text_with_its_last_break_out(xwpe):
    _own_selection(b"ABC\nDEF\n")
    xwpe.key("Down")
    xwpe.key("Home")
    xwpe.key("ctrl+v")
    xwpe.key("ctrl+u")
    assert _saved(xwpe) == BASE
