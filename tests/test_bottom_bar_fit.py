"""Every bottom bar a user can reach is drawn whole at 80 columns.

The row's last entry is the way out (Alt-X Quit in the Borland style, ^Q Quit
in the Modern one).  A bar whose entries are laid out one column too wide
draws "Alt-X Qui".  Each row opens the window that owns the bar, at 80
columns, and reads the last screen row as a user sees it.  The column table
the layout is made from is checked by tests/test_bindings.c.

Each state also names an entry only its own bar carries, so keys that stopped
opening the window the state names read the editor's bar and fail, instead of
passing on a way out that is whole there too.

The Borland style names Alt-X on every bar; the Modern style names Ctrl-Q on
the editor bars and keeps Alt-X on the others it does not rename.

The assistant adds two bars of its own: one for a plain file, and one for a
file that has both a language server and the assistant, which carries the two
entries whose text can grow.  Both need a build with the assistant in it.
"""
import pytest

import wpe_driver
from build_config import requires
from wpe_driver import ALT, WpeSession

MODERN = {"XWPE_KEYS": "modern"}
BORLAND = {"XWPE_KEYS": "borland"}
COLS = 80
F1 = "\x1bOP"
QUIT_WORDS = ("Alt-X Quit", "^Q Quit")

# (id, filename, seed, the keys that bring the bar up, an entry of that bar)
STATES = [
    ("plain-text", "t.txt", "abc\n", [], "Save"),
    ("c-file-language-server-bar", "t.c", "int main(void){return 0;}\n", [], "Alt-Q ?"),
    ("python-file-pyright-bar", "t.py", "x = 1\n", [], "Alt-Q ?"),
    ("go-file", "t.go", "package main\n", [], "Alt-Q ?"),
    ("rust-file", "t.rs", "fn main() {}\n", [], "Alt-Q ?"),
    ("messages-window", "t.txt", "abc\n", [ALT.WINDOW, "m"], "PreV. Err."),
    ("file-manager", "t.txt", "abc\n", [ALT.FILE, "m"], "Remove"),
    ("help-viewer", "t.txt", "abc\n", [F1], "<BSP> Back"),
]
IDS = [s[0] for s in STATES]


def _last_row(w):
    return w.display()[-1]


def _bar_of(tmp_path, filename, seed, keys, env):
    """The bottom bar of the window @keys bring up, in the style @env names."""
    with WpeSession(str(tmp_path), seed, filename=filename, cols=COLS,
                    env_extra=env) as w:
        if keys:
            w.key(*keys, delay=0.7)
        return _last_row(w).rstrip()


# @scenario SC-modern-keymap-21
@pytest.mark.parametrize("extra", [BORLAND, MODERN], ids=["borland", "modern"])
@pytest.mark.parametrize("state", STATES, ids=IDS)
def test_the_bar_ends_with_a_whole_quit_entry_at_80_columns(tmp_path, extra, state):
    _, filename, seed, keys, entry = state
    bar = _bar_of(tmp_path, filename, seed, keys, extra)
    assert entry in bar, repr(bar)
    assert bar.endswith(QUIT_WORDS), repr(bar)


AI_ENV = {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock"}
AI_ENTRY = "Alt-A AI"          # the assistant's own entry, on both of its bars
LSP_ENTRY = "Alt-Q ?"          # the language server's entry, named after it

# (id, filename, seed, the entries the bar must also carry)
AI_STATES = [
    ("assistant-plain-file-bar", "t.txt", "abc\n", (AI_ENTRY,)),
    ("assistant-and-language-server-bar", "t.py", "x = 1\n", (AI_ENTRY, LSP_ENTRY)),
]
AI_IDS = [s[0] for s in AI_STATES]


# @scenario SC-modern-keymap-21
@requires("enable-ai")
@pytest.mark.parametrize("extra", [BORLAND, MODERN], ids=["borland", "modern"])
@pytest.mark.parametrize("state", AI_STATES, ids=AI_IDS)
def test_the_assistant_bar_ends_with_a_whole_quit_entry_at_80_columns(tmp_path, extra,
                                                                      state):
    """The assistant's entry takes the room of the search hint, and a file that
    also has a language server carries both named entries.  A server's name is
    the one part of a bar that grows with what is installed, so this is the bar
    most likely to push the way out off the edge."""
    _, filename, seed, entries = state
    env = dict(extra, **AI_ENV)
    bar = _bar_of(tmp_path, filename, seed, [], env)
    for entry in entries:
        assert entry in bar, repr(bar)
    assert bar.endswith(QUIT_WORDS), repr(bar)
