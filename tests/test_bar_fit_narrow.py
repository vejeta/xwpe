"""The bottom bar of a window keeps whole words, and Quit and Help, on a screen too narrow for all of it.

The bar (F1 Help, F2 Save, ..., Alt-X Quit) stood at fixed columns made for 80, and the right of it was cut by the
screen: at 60 columns the editor lost F9 Build and Alt-X Quit, the File Manager its Close and Quit.  The entries
that do not fit go whole now, Quit and Help last, then the window's own key and Close, and the rest are packed to
the left; a click lands on the word that is drawn.  On a screen as wide as the bar was made for not one cell of
the ten bars changes (tests/data/bar-rows-wide.json holds them as they were).

Run: WPE_BIN=$PWD/wpe tests/.venv/bin/python -m pytest -q tests/test_bar_fit_narrow.py
"""
import contextlib
import json
import os

import pytest

from wpe_driver import WpeSession, wait_until

SEED = "int main(void){return 0;}\n"
HERE = os.path.dirname(os.path.abspath(__file__))
# window name: (menu, row, a file name; a plain name so the bar has no language server of this machine)
WINDOWS = {
    "editor": (None, None, "t.txt"),
    "file-manager": ("f", "m", "t.c"),
    "save-as": ("f", "a", "t.c"),
    "execute": ("f", "e", "t.c"),
    "read-block": ("b", "r", "t.c"),
    "new-project": ("p", "n", "t.c"),
    "open-project": ("p", "p", "t.c"),
    "help": ("h", "i", "t.c"),
    "window-list": ("w", "l", "t.c"),
    "options-colors": ("o", "c", "t.txt"),
}
QUIT, HELP = "Alt-X Quit", "F1 Help"
CLICK_ROW = 24


@contextlib.contextmanager
def _window(tmp_path, name, cols, rows=24, env=None):
    """A session with the window @name up, on a screen of @cols by @rows, with @env added to its environment."""
    menu, row, filename = WINDOWS[name]
    with WpeSession(str(tmp_path), SEED, filename=filename, cols=cols, rows=rows, wait=1.5, env_extra=env) as s:
        if menu:
            s.menu("\033" + menu, row)
        yield s


def _bar(s):
    return s.display()[-1]


def _golden():
    with open(os.path.join(HERE, "data", "bar-rows-wide.json")) as fh:
        return json.load(fh)


# @scenario SC-bar-fit-01
@pytest.mark.parametrize("cols", [100, 80])
@pytest.mark.parametrize("name", sorted(WINDOWS))
def test_not_one_cell_of_a_bar_changes_where_it_fitted(tmp_path, name, cols):
    want = _golden()["%s@%d" % (name, cols)]
    with _window(tmp_path, name, cols) as s:
        assert wait_until(s, lambda: _bar(s) == want, 10, what="the bar as it was"), "%r\n%r" % (_bar(s), want)


# @scenario SC-bar-fit-02
@pytest.mark.parametrize("cols", [60, 40])
@pytest.mark.parametrize("name", sorted(WINDOWS))
def test_a_narrow_bar_has_whole_words_and_keeps_help_and_quit(tmp_path, name, cols):
    words = set(_golden()["%s@100" % name].split())
    with _window(tmp_path, name, cols) as s:
        assert wait_until(s, lambda: HELP in _bar(s) and QUIT in _bar(s), 10,
                          what="Help and Quit on the bar"), repr(_bar(s))
        cut = [w for w in _bar(s).split() if w not in words]
        assert cut == [], "a word of the bar is cut: %r in %r" % (cut, _bar(s))


# @scenario SC-bar-fit-06
@pytest.mark.parametrize("cols", [60, 40])
def test_the_modern_style_bar_keeps_whole_words_and_its_quit(tmp_path, cols):
    """The Modern style names its own keys (^Q Quit); its bar is laid out for 80 columns as well."""
    env = {"XWPE_KEYS": "modern"}
    (tmp_path / "wide").mkdir()
    with WpeSession(str(tmp_path / "wide"), SEED, filename="t.txt", cols=100, rows=24, wait=1.5, env_extra=env) as wide:
        words = set(_bar(wide).split())
    with WpeSession(str(tmp_path), SEED, filename="t.txt", cols=cols, rows=24, wait=1.5, env_extra=env) as s:
        assert wait_until(s, lambda: "^Q Quit" in _bar(s) and HELP in _bar(s), 10, what="Help and Quit"), repr(_bar(s))
        cut = [w for w in _bar(s).split() if w not in words]
        assert cut == [], "a word of the Modern bar is cut: %r in %r" % (cut, _bar(s))


# @scenario SC-bar-fit-05
def test_the_bar_of_a_source_window_in_a_debug_session_keeps_whole_words_and_a_way_out(tmp_path):
    """The bar changes while a session runs (the keys that drive it), and it must hold at 60 columns as well:
    whole words, the Help entry and the entry that ends the session or the editor."""
    from test_debugger_integration import _bottom_bar, _c_session, _need, _source_window_on_top, _start_c_session

    _need("gcc", "gdb")
    seen = {}
    for cols in (80, 60):
        folder = tmp_path / ("c%d" % cols)
        folder.mkdir()
        with _c_session(folder, cols=cols, rows=24) as w:
            _start_c_session(w)
            _source_window_on_top(w)
            seen[cols] = _bottom_bar(w)
    words = set(seen[80].split())
    cut = [x for x in seen[60].split() if x not in words]
    assert HELP in seen[60], repr(seen[60])
    assert cut == [], "a word of the debug bar is cut at 60 columns: %r in %r" % (cut, seen[60])
    assert "Quit" in seen[60] or "Stop" in seen[60], repr(seen[60])


# @scenario SC-bar-fit-03
def test_a_click_on_quit_answers_it_where_it_is_drawn(tmp_path):
    with _window(tmp_path, "editor", 40) as s:
        bar = _bar(s)
        assert HELP in bar and QUIT in bar, repr(bar)
        x = bar.index(QUIT) + len(QUIT) // 2
        s.key("\033[<0;%d;%dM" % (x + 1, CLICK_ROW), delay=0.2)
        s.key("\033[<0;%d;%dm" % (x + 1, CLICK_ROW), delay=0.5)
        assert s.ended_within(10) is not None, "the click on Quit did not end the editor"
