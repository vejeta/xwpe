"""F9 reads the headers of a source to see whether it must be compiled again.

Headers that include each other are ordinary C, kept apart by their guards.
The look at them followed every include line with no memory of what it had
read, so two such headers ended the editor with a segmentation fault once the
object existed, and a long chain of headers ran out of open files.

Run: WPE_BIN=$PWD/wpe tests/.venv/bin/python -m pytest -q tests/test_header_loop.py
"""
import os

import pytest

from host_tools import needs
from wpe_driver import WpeSession, wait_screen

pytestmark = needs("gcc")

F9 = "\033[20~"
BUILD_WAIT = 30
DONE = "0 errors"
CURRENT = "is up to date"
CHAIN = 10000


def _header(ws, name, includes, guarded=True):
    """@name includes @includes.  The guard keeps the compiler out of the loop;
    an unguarded one is included where the compiler never looks."""
    lines = "".join('#include "%s"\n' % other for other in includes)
    path = ws / name
    path.parent.mkdir(parents=True, exist_ok=True)
    if guarded:
        macro = "G_%s" % "".join(c if c.isalnum() else "_" for c in name)
        path.write_text("#ifndef %s\n#define %s\n%s#endif\n" % (macro, macro, lines))
    else:
        path.write_text("#ifdef NOT_DEFINED\n%s#endif\n" % lines)


def _pair(ws):
    _header(ws, "h1.h", ["h2.h"])
    _header(ws, "h2.h", ["h1.h"])


def _three(ws):
    _header(ws, "h1.h", ["h2.h"])
    _header(ws, "h2.h", ["h3.h"])
    _header(ws, "h3.h", ["h1.h"])


def _itself(ws):
    _header(ws, "h1.h", ["h1.h"])


def _through_a_link(ws):
    _header(ws, "h1.h", ["l.h"])
    (ws / "l.h").symlink_to("h1.h")


def _through_folders(ws):
    _header(ws, "h1.h", ["sub/h2.h"])
    _header(ws, "sub/h2.h", ["../h1.h"], guarded=False)


def _two_loops(ws):
    _header(ws, "h1.h", ["h2.h", "h3.h"])
    _header(ws, "h2.h", ["h1.h", "h3.h"])
    _header(ws, "h3.h", ["h1.h", "h2.h"])


def _chain(ws):
    for n in range(1, CHAIN):
        _header(ws, "h%d.h" % n, ["h%d.h" % (n + 1)], guarded=False)
    _header(ws, "h%d.h" % CHAIN, [], guarded=False)


SHAPES = [_pair, _three, _itself, _through_a_link, _through_folders, _two_loops, _chain]


# @scenario SC-compile-45
@pytest.mark.parametrize("shape", SHAPES, ids=[f.__name__[1:].replace("_", "-") for f in SHAPES])
def test_headers_that_include_each_other_are_read_once(tmp_path, shape):
    """F9 builds, and F9 again says there is nothing to build."""
    shape(tmp_path)
    source = '#include "h1.h"\nint main(void) { return 0; }\n'
    with WpeSession(str(tmp_path), source, filename="b.c",
                    env_extra={"XWPE_UI_TRACE": str(tmp_path / "ui.trace")}) as s:
        s.key(F9, delay=0.8)
        assert wait_screen(s, DONE, tmo=BUILD_WAIT), "\n".join(s.display())
        s.key(F9, delay=0.8)
        said = wait_screen(s, CURRENT, tmo=BUILD_WAIT)
        screen = "\n".join(s.display())
        assert s.alive(), "the editor ended:\n" + screen
    assert said, screen
    assert os.path.exists(str(tmp_path / "b.o")) or os.path.exists(str(tmp_path / "b.e")), screen
