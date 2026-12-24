"""The key behind a prefix does not answer the overwrite question (X11).

File > Save As onto a file that exists asks "<name> already exists. Overwrite it?".  Alt-A and Ctrl-K start
keys of two presses; the y behind one is part of it, so the file stays as it was.

The terminal rows are tests/test_dialog_prefix_key.py.  The Wayland twin runs the body of this module
(tests/wayland/test_dialog_prefix_overwrite.py).

Run: XWPE_BIN=$PWD/xwpe tests/.venv/bin/python -m pytest -q tests/x11/test_dialog_prefix_overwrite.py
"""
import os

import pytest

from conftest import wait_for

OLD = "old\n"
SETTLE_S = 1.2


@pytest.mark.parametrize("prefix", ["alt+a", "ctrl+k"])
def test_the_key_behind_a_prefix_does_not_overwrite_a_file(xwpe, prefix):
    other = os.path.join(os.path.dirname(xwpe.srcfile), "other.txt")
    with open(other, "w") as fh:
        fh.write(OLD)
    wait_for(lambda: xwpe.proc.poll() is None, "the editor to be alive", 3.0)
    xwpe.menu("f", "a", delay=SETTLE_S)             # File > Save As: the File Manager
    xwpe.type("other.txt")
    xwpe.key("Return", delay=SETTLE_S)             # the question about the file that exists
    xwpe.key(prefix, delay=0.3)
    xwpe.key("y", delay=2 * SETTLE_S)              # a file that is replaced is replaced by then
    with open(other) as fh:
        assert fh.read() == OLD, "%s y overwrote the file" % prefix
    xwpe.key("Escape", delay=0.5)
