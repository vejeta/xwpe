"""The bottom bar on a narrow screen in the cases tests/test_bar_fit_narrow.py does not walk.

- A project is open: the right edge of the bottom row is the project's label ("Project: demo.prj").  No entry
  stands under it, Quit is whole, with the project's window on top and with the editor's, at 80, 60, 50 and 40
  columns, and a click on Quit ends the editor.
- The Modern key style: the ten windows keep whole words and their Quit (^Q Quit, Alt-X Quit on the others) at 60
  and 40 columns.
(The debugger's Stack window shows its bar only for a frame that names no file, and the row on the bottom row is the
frame's path otherwise; that bar is drawn by the same function and is not walked here.)

Run: WPE_BIN=$PWD/wpe tests/.venv/bin/python -m pytest -q tests/test_bar_more_windows.py
"""
import pytest

from test_bar_fit_narrow import WINDOWS, _golden, _window
from wpe_driver import ALT, WpeSession, wait_until

SEED = "int main(void){return 0;}\n"
PROJECT = "CMP=\tgcc\nEXENAME=\tdemo\nFILES=\tmain.c\n"
LABEL = "Project: demo.prj"
QUIT = "Alt-X Quit"
F6 = "\033[17~"                    # the next window
CLICK_ROW = 24
LABEL_WIDTHS = [80, 60, 50, 40]
MODERN = {"XWPE_KEYS": "modern"}
MODERN_QUITS = ("^Q Quit", "Alt-X Quit")


def _bar(s):
    return s.display()[-1]


def _project_session(tmp_path, cols):
    (tmp_path / "demo.prj").write_text(PROJECT)
    return WpeSession(str(tmp_path), SEED, filename="main.c", cols=cols, rows=24, wait=1.5)


def _open_project(s):
    s.menu(ALT.PROJECT, "p")
    s.key("\r", delay=0.5)               # to the Files list
    s.key("\r", delay=1.0)               # open demo.prj
    assert wait_until(s, lambda: LABEL in _bar(s), 10, what="the project label on the bottom row"), "\n".join(s.display())


# @scenario SC-bar-fit-10
@pytest.mark.parametrize("front", ["project", "editor"])
@pytest.mark.parametrize("cols", LABEL_WIDTHS)
def test_no_entry_stands_under_the_label_and_quit_is_whole(tmp_path, cols, front):
    with _project_session(tmp_path, cols) as s:
        _open_project(s)
        if front == "editor":
            s.key(F6, delay=0.6)
        assert wait_until(s, lambda: LABEL in _bar(s) and QUIT in _bar(s), 10, what="Quit and the label"), repr(_bar(s))
        bar = _bar(s)
        assert bar.index(QUIT) + len(QUIT) <= bar.index(LABEL), "Quit stands under or past the label: %r" % bar


# @scenario SC-bar-fit-10
@pytest.mark.parametrize("cols", [60, 40])
def test_a_click_on_quit_with_a_project_label_ends_the_editor(tmp_path, cols):
    with _project_session(tmp_path, cols) as s:
        _open_project(s)
        bar = _bar(s)
        assert QUIT in bar, repr(bar)
        x = bar.index(QUIT) + len(QUIT) // 2
        s.key("\033[<0;%d;%dM" % (x + 1, CLICK_ROW), delay=0.2)
        s.key("\033[<0;%d;%dm" % (x + 1, CLICK_ROW), delay=0.5)
        assert s.ended_within(10) is not None, "the click on Quit did not end the editor: %r" % _bar(s)


# @scenario SC-bar-fit-11
@pytest.mark.parametrize("cols", [60, 40])
@pytest.mark.parametrize("name", sorted(WINDOWS))
def test_the_modern_style_bar_of_each_window_keeps_whole_words_and_its_quit(tmp_path, name, cols):
    wide = tmp_path / "wide"
    wide.mkdir()
    with _window(wide, name, 100, env=MODERN) as w:
        words = set(_bar(w).split())
    with _window(tmp_path, name, cols, env=MODERN) as s:
        assert wait_until(s, lambda: any(q in _bar(s) for q in MODERN_QUITS), 10, what="Quit on the bar"), repr(_bar(s))
        cut = [x for x in _bar(s).split() if x not in words]
        assert cut == [], "a word of the Modern bar is cut: %r in %r" % (cut, _bar(s))

