"""Every bottom bar a user can reach is drawn whole at 80 columns.

The row's last entry is the way out (Alt-X Quit in the Borland style, ^Q Quit
in the Modern one).  A bar whose entries are laid out one column too wide
draws "Alt-X Qui".  Each row opens the window that owns the bar, at 80
columns, and reads the last screen row as a user sees it.  The column table
the layout is made from is checked by tests/test_bindings.c.

The Borland style names Alt-X on every bar; the Modern style names Ctrl-Q on
the editor bars and keeps Alt-X on the others it does not rename.
"""
import pytest

import wpe_driver
from wpe_driver import ALT, WpeSession

MODERN = {"XWPE_KEYS": "modern"}
BORLAND = {"XWPE_KEYS": "borland"}
COLS = 80
F1 = "\x1bOP"
QUIT_WORDS = ("Alt-X Quit", "^Q Quit")

# (id, filename, seed, the keys that bring the bar up)
STATES = [
    ("plain-text", "t.txt", "abc\n", []),
    ("c-file-language-server-bar", "t.c", "int main(void){return 0;}\n", []),
    ("python-file-pyright-bar", "t.py", "x = 1\n", []),
    ("go-file", "t.go", "package main\n", []),
    ("rust-file", "t.rs", "fn main() {}\n", []),
    ("messages-window", "t.txt", "abc\n", [ALT.WINDOW, "m"]),
    ("file-manager", "t.txt", "abc\n", [ALT.FILE, "o"]),
    ("help-viewer", "t.txt", "abc\n", [F1]),
]
IDS = [s[0] for s in STATES]


def _last_row(w):
    return w.display()[-1]


# @scenario SC-modern-keymap-21
@pytest.mark.parametrize("extra", [BORLAND, MODERN], ids=["borland", "modern"])
@pytest.mark.parametrize("state", STATES, ids=IDS)
def test_the_bar_ends_with_a_whole_quit_entry_at_80_columns(tmp_path, extra, state):
    _, filename, seed, keys = state
    with WpeSession(str(tmp_path), seed, filename=filename, cols=COLS,
                    env_extra=extra) as w:
        if keys:
            w.key(*keys, delay=0.7)
        bar = _last_row(w).rstrip()
        assert bar.endswith(QUIT_WORDS), repr(bar)
