"""A letter and its accent take one cell wherever a column is counted.

test_beautify_lays_out_accents_as_it_lays_out_letters

Run: WPE_BIN=$PWD/wpe pytest tests/test_cluster_surfaces.py
"""
import pytest

from edit_model.oracle import alt
from wpe_driver import WpeSession

BEAUTIFY = ["\x0f", "b", alt("g"), alt("e"), alt("o")]   # Run > Beautify
SAVE = ["\033OQ"]                                        # F2
NFD_E = "e\u0301"
# Text behind which a line's later columns are counted; %s is `e` or NFD_E.
SHAPES = {
    "brace_after_text": "f(){\nif (\"%s%s%s\") { x = 1;\ny = 2;\n}\n}\n",
    "label_and_brace": "f(){\nswitch (c) {\ncase '%s': { z(\"%s%s\"); {\n"
                       "w = 1;\n}\n}\n}\n}\n",
    "two_braces": "f(){\nint %s%s%s[] = { { 1,\n2 },\n{ 3 } };\n}\n",
}


def _beautified(tmp_path, text):
    with WpeSession(str(tmp_path), text, filename="t.c") as w:
        w.key(*BEAUTIFY, delay=0.6)
        w.key(*SAVE, delay=0.6)
        assert w.alive(), "\n".join(w.display())
        with open(tmp_path / "t.c", "rb") as fh:
            return fh.read().decode("utf-8")


# @scenario SC-cluster-surfaces-01
@pytest.mark.parametrize("shape", sorted(SHAPES))
def test_beautify_lays_out_accents_as_it_lays_out_letters(tmp_path, shape):
    """Beautify gives a file with accents typed after their letters the
    layout it gives the same file with plain letters."""
    made = {}
    for name, letter in (("plain", "e"), ("accented", NFD_E)):
        folder = tmp_path / name
        folder.mkdir()
        made[name] = _beautified(folder, SHAPES[shape].replace("%s", letter))
    got = made["accented"].replace(NFD_E, "e").split("\n")
    assert got == made["plain"].split("\n"), got
