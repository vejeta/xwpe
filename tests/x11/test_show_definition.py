"""Show Definition (Ctrl-O S) in the graphical editor lands on the definition
the symbol scan lists, in a C file and in a Python file.

Twin of tests/test_show_definition.py: the scan and the jump are shared code,
but the graphical editor reads its keys by another road, so the key path is
run here too.  Each row types a marker where the cursor landed, saves, and
reads the marker off the disk.

The wayland twin runs this same body.
"""
import pytest

from conftest import changed_pixels, wait_for

PAINT_WAIT_S = 20           # a key's effect, or a frame that has stopped changing
MARK = "@@"
C_SOURCE = "int pad;\n#define LIMIT 9\nint run(int a)\n{\n  return a;\n}\n"
PY_SOURCE = "import os\n\ndef greet(who):\n    return who\n"
C_SESSION = {"XWPE_TEST_SOURCE": C_SOURCE}
PY_SESSION = {"XWPE_TEST_FILE": "t.py", "XWPE_TEST_SOURCE": PY_SOURCE}


def _frame_is_still(xwpe):
    """An event for wait_for: the screen, once two looks in a row are equal."""
    seen = []

    def look():
        frame = xwpe.screenshot()
        if seen and changed_pixels(seen[-1], frame) == 0:
            return frame
        seen.append(frame)
        return None
    return look


def _after(xwpe, what, send):
    """Run send(), which presses the keys, then wait for the screen to change
    because of them and to stop changing."""
    before = xwpe.screenshot()
    send()
    wait_for(lambda: changed_pixels(before, xwpe.screenshot()) > 0 or None,
             what + ": the screen changing", PAINT_WAIT_S)
    return wait_for(_frame_is_still(xwpe), what + ": a still frame", PAINT_WAIT_S)


def _landing(xwpe):
    """Type the marker, save, and return the (row, column) of the marker in
    the saved file, or None."""
    xwpe.type(MARK)
    xwpe.save()
    for y, text in enumerate(xwpe.saved_text().split("\n")):
        if MARK in text:
            return y, text.index(MARK)
    return None


def _show_definition(xwpe, word):
    _after(xwpe, "Ctrl-O s opens Show Definition", lambda: xwpe.key("ctrl+o", "s"))
    _after(xwpe, word + " typed", lambda: xwpe.type(word))
    _after(xwpe, "Return shows the definition", lambda: xwpe.key("Return"))


# @scenario SC-palette-symbols-P1x
@pytest.mark.parametrize("xwpe", [C_SESSION], indirect=True)
@pytest.mark.parametrize("name,row", [("LIMIT", 1), ("run", 2)])
def test_x11_show_definition_lands_after_a_c_name(xwpe, name, row):
    """Ctrl-O S on a #define and on a function puts the cursor right after
    the name."""
    wait_for(_frame_is_still(xwpe), "start: a still frame", PAINT_WAIT_S)
    _show_definition(xwpe, name)
    line = C_SOURCE.split("\n")[row]
    assert _landing(xwpe) == (row, line.index(name) + len(name))


# @scenario SC-palette-symbols-P2x
@pytest.mark.parametrize("xwpe", [PY_SESSION], indirect=True)
def test_x11_show_definition_finds_a_python_def(xwpe):
    """Ctrl-O S on a Python def: the old scan read every file as C and found
    nothing."""
    wait_for(_frame_is_still(xwpe), "start: a still frame", PAINT_WAIT_S)
    _show_definition(xwpe, "greet")
    line = PY_SOURCE.split("\n")[2]
    assert _landing(xwpe) == (2, line.index("greet") + len("greet"))
