"""A message box is cut again when the screen changes size, and keeps what the user chose.

The quit box that names a changed file and the wastebasket carries a check box.  Its words and buttons are
cut for the screen as it is: at a size where the words do not show it takes no answer but Esc and Enter is
never a yes (the quit letters stay, the user asked for them), and when the screen grows the buttons are back.
The check box he ticked before the resize is still ticked after it.
"""
import pytest

from test_editor_end import BASKET_LINE, QUIT_NOW, SAVE_ALL, _basket, _entries
from test_editor_end_evidence import ASK_S, EDITOR_END_S, ENTER, ESC, _blob
from wpe_driver import ALT, WpeSession, wait_until

SMALL_SIZES = [(40, 12), (30, 6)]


def _open_quit_box(w):
    w.key("X", delay=0.4)                       # a changed file: the one box names it and the wastebasket
    w.menu(ALT.FILE, "q", delay=0.0)
    assert wait_until(w, lambda: BASKET_LINE in _blob(w), ASK_S, what="the quit box"), _blob(w)


def _quit_box_screen(tmp_path, cols, rows, then=None):
    """The screen with the quit box open on a terminal of @cols x @rows, after it was resized to @then."""
    tmp_path.mkdir(parents=True, exist_ok=True)
    _basket(tmp_path)
    with WpeSession(str(tmp_path), "int a;\n", cols=cols, rows=rows, wait=1.5) as w:
        w.key("X", delay=0.4)
        w.menu(ALT.FILE, "q", delay=0.0)
        assert wait_until(w, lambda: "[ ] Empty" in _blob(w), ASK_S, what="the quit box"), _blob(w)
        if then is not None:
            w.resize(*then)
            assert wait_until(w, lambda: w.display()[0].strip() != "", ASK_S, what="the screen at the new size")
        return list(w.display()[1:-1])


# @scenario SC-editor-end-121
@pytest.mark.parametrize("first,then", [((30, 24), (80, 24)), ((80, 24), (30, 24)), ((60, 15), (80, 24))],
                         ids=["30-to-80", "80-to-30", "60x15-to-80"])
def test_the_quit_box_after_a_resize_is_the_box_a_screen_of_that_size_opens(tmp_path, first, then):
    """The names of the unsaved files and the check box's words are made again for the width: the box
    holds the rows a box opened at the new size holds, not the words that were cut at the old size."""
    after = _quit_box_screen(tmp_path / "a", *first, then=then)
    fresh = _quit_box_screen(tmp_path / "b", *then)
    assert after == fresh, "the resized box is not the box of its size:\n%s\n---\n%s" % ("\n".join(after),
                                                                                     "\n".join(fresh))


# @scenario SC-editor-end-121
@pytest.mark.parametrize("cols", [40, 36, 33, 30])
def test_the_check_box_of_the_quit_box_takes_its_letter_on_a_narrow_screen(tmp_path, cols):
    """The box with its words cut still fits the screen, so it is not held: `e` ticks the wastebasket."""
    _basket(tmp_path)
    with WpeSession(str(tmp_path), "int a;\n", cols=cols, rows=24, wait=1.5) as w:
        w.key("X", delay=0.4)
        w.menu(ALT.FILE, "q", delay=0.0)
        assert wait_until(w, lambda: "[ ] Empty" in _blob(w), ASK_S, what="the quit box"), _blob(w)
        w.key("e", delay=0.4)
        assert wait_until(w, lambda: "[X] Empty" in _blob(w), ASK_S, what="the box ticked"), _blob(w)
        w.key(ESC, delay=0.4)


# @scenario SC-editor-end-121
def test_a_ticked_check_box_is_still_ticked_after_the_screen_changed_size(tmp_path):
    basket = _basket(tmp_path)
    with WpeSession(str(tmp_path), "int a;\n", wait=1.5) as w:
        _open_quit_box(w)
        w.key("e", delay=0.4)                   # the wastebasket's check box
        for cols, rows in SMALL_SIZES + [(80, 24)]:
            w.resize(cols, rows)
        assert wait_until(w, lambda: BASKET_LINE in _blob(w) and QUIT_NOW in _blob(w), ASK_S,
                          what="the box whole again"), _blob(w)
        assert _entries(basket) == ["old.txt"]
        w.key("q", delay=0.4)                   # Quit without saving
        code = w.ended_within(EDITOR_END_S)
    assert code == 0, code
    assert _entries(basket) == [], "the check box he ticked was not ticked after the resize"


# @scenario SC-editor-end-121
def test_a_box_is_cut_again_to_a_narrower_screen_and_keeps_its_buttons(tmp_path):
    """At 32 columns the words wrap narrower and every button is still on the screen: the box is not the
    80-column box clipped."""
    _basket(tmp_path)
    with WpeSession(str(tmp_path), "int a;\n", wait=1.5) as w:
        _open_quit_box(w)
        w.resize(32, 24)
        assert wait_until(w, lambda: "Cancel" in _blob(w) and "Quit" in _blob(w), ASK_S,
                          what="the whole box at 32 columns"), _blob(w)
        w.key(ESC, delay=0.6)
        assert w.alive()


# @scenario SC-editor-end-121
def test_enter_on_a_box_the_screen_cut_is_a_cancel_never_a_yes(tmp_path):
    basket = _basket(tmp_path)
    with WpeSession(str(tmp_path), "int a;\n", wait=1.5) as w:
        _open_quit_box(w)
        w.resize(30, 6)
        w.key(ENTER, delay=0.6)                 # Enter is never a yes on a box nobody can read
        assert w.alive(), "Enter ended the editor on a box that was cut"
        w.resize(80, 24)
        assert wait_until(w, lambda: BASKET_LINE not in _blob(w), ASK_S,
                          what="the box closed by the Cancel Enter means"), _blob(w)
        assert (tmp_path / "t.c").read_text() == "int a;\n", "the file was written by an Enter on a cut box"
    assert _entries(basket) == ["old.txt"]


# @scenario SC-editor-end-121
def test_a_box_the_screen_cut_has_its_buttons_back_when_it_grows(tmp_path):
    _basket(tmp_path)
    with WpeSession(str(tmp_path), "int a;\n", wait=1.5) as w:
        _open_quit_box(w)
        w.resize(30, 6)
        w.resize(80, 24)
        assert wait_until(w, lambda: SAVE_ALL in _blob(w) and QUIT_NOW in _blob(w), ASK_S,
                          what="the buttons back"), _blob(w)
        w.key(ESC, delay=0.6)                   # Cancel: the editor stays
        assert w.alive()
        assert wait_until(w, lambda: BASKET_LINE not in _blob(w), ASK_S, what="the box closed"), _blob(w)
