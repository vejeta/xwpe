"""A question the screen cuts keeps its buttons in view, scrolls its words, and takes no answer that costs before they were read.

Close window on a changed file asks "Do you want to save?" in a box of three rows of words and three buttons.
On a screen with few rows the frame holds fewer rows than that: the buttons stay at the bottom, Up, Down,
PgUp, PgDn and the mouse wheel move the words above them, and the Yes and the No (which gives the file up)
wait until every row of the words was on the screen.  Cancel and Esc answer at once.
"""
import pytest
from wpe_driver import WpeSession

SEED = "int main(void){return 0;}\n" * 5
CLOSE = "\x17"                      # Ctrl-W
DOWN = "\033[B"
UP = "\033[A"
PAGE_DOWN = "\033[6~"
WHEEL_DOWN = "\033[<65;5;3M"        # SGR mouse: one step of the wheel down, over the box
ALT_Y = "\033y"
ALT_N = "\033n"
ESC = "\033"
COLS = 40
BUTTONS = ("Yes", "No", "Cancel")
LAST_ROW_WORD = "Do you want"       # the last row of the words: "Do you want to save File ?"
PAGES_AT_MOST = 12


def _screen(s):
    return "\n".join(s.display())


def _asking(s):
    """True while the question's buttons are on the screen."""
    shown = _screen(s)
    return all(word in shown for word in BUTTONS)


def _open_question(s):
    s.key("zz", delay=0.3)              # the window is changed now
    s.key(CLOSE, delay=1.6)             # the question opens; its first second of quiet is over
    assert _asking(s), "no question with its buttons in view:\n" + _screen(s)


def _read_to_the_end(s, key):
    for _ in range(PAGES_AT_MOST):
        if LAST_ROW_WORD in _screen(s):
            return
        s.key(key, delay=0.5)
    assert LAST_ROW_WORD in _screen(s), "the last row of the words never came into view:\n" + _screen(s)


def test_the_buttons_of_a_cut_question_are_in_view(tmp_path):
    with WpeSession(str(tmp_path), SEED, cols=COLS, rows=9) as s:
        _open_question(s)


def test_a_yes_to_a_cut_question_waits_until_all_its_words_were_in_view(tmp_path):
    with WpeSession(str(tmp_path), SEED, cols=COLS, rows=9) as s:
        _open_question(s)
        s.key(ALT_Y, delay=0.8)
        assert _asking(s), "a yes was taken to words that were not all in view:\n" + _screen(s)
        _read_to_the_end(s, DOWN)
        s.key(ALT_Y, delay=1.0)
        assert not _asking(s), "the yes is not taken after all the words were in view:\n" + _screen(s)


@pytest.mark.parametrize("rows", [8, 9, 10, 11, 12])
def test_pages_down_reach_the_last_row_at_every_height_and_then_the_yes_comes(tmp_path, rows):
    with WpeSession(str(tmp_path), SEED, cols=COLS, rows=rows) as s:
        _open_question(s)
        _read_to_the_end(s, PAGE_DOWN)
        s.key(ALT_Y, delay=1.0)
        assert not _asking(s), "PgDn read the words to the end and the yes was still refused:\n" + _screen(s)


def test_a_question_whose_words_just_fit_without_their_blank_row_is_answered_at_once(tmp_path):
    with WpeSession(str(tmp_path), SEED, cols=COLS, rows=10) as s:
        _open_question(s)
        shown = _screen(s)
        assert "NOT saved" in shown and "Do you want to save" in shown, "words are out of view:\n" + shown
        s.key(ALT_Y, delay=1.0)
        assert not _asking(s), "all the words are in view and the yes was refused:\n" + _screen(s)


@pytest.mark.parametrize("rows", [8, 9])
def test_the_wheel_reaches_the_last_row_at_every_height_and_then_the_yes_comes(tmp_path, rows):
    with WpeSession(str(tmp_path), SEED, cols=COLS, rows=rows) as s:
        _open_question(s)
        before = _screen(s)
        s.key(WHEEL_DOWN, delay=0.6)
        assert _screen(s) != before, "the wheel moved no row:\n" + before
        _read_to_the_end(s, WHEEL_DOWN)
        s.key(ALT_Y, delay=1.0)
        assert not _asking(s), "the wheel read the words to the end and the yes was still refused:\n" + _screen(s)


def test_with_one_row_of_words_in_view_the_line_says_which_key_shows_the_rest(tmp_path):
    with WpeSession(str(tmp_path), SEED, cols=COLS, rows=8) as s:
        _open_question(s)
        s.key(ALT_Y, delay=0.8)
        assert "PgDn" in _screen(s), "the line does not say which key shows the rest:\n" + _screen(s)


# @scenario SC-editor-end-140
def test_no_step_shows_the_box_without_words(tmp_path):
    """One row of the words is in view.  Down, and Up on the way back, pass over the blank row between the two
    sentences, and the yes comes once both were read."""
    with WpeSession(str(tmp_path), SEED, cols=COLS, rows=8) as s:
        _open_question(s)
        for key in (DOWN, DOWN, UP, UP, DOWN, DOWN):
            shown = _screen(s)
            assert "NOT saved" in shown or LAST_ROW_WORD in shown, "a box with buttons and no words:\n" + shown
            s.key(key, delay=0.4)
        assert LAST_ROW_WORD in _screen(s), _screen(s)
        s.key(ALT_Y, delay=1.0)
        assert not _asking(s), "both sentences were read and the yes was refused:\n" + _screen(s)


@pytest.mark.parametrize("rows,whole", [(8, "PgDn shows more first"), (6, "Needs a screen of 29 x 8")])
def test_at_30_columns_the_line_keeps_the_key_and_the_size(tmp_path, rows, whole):
    """It was cut to "PgDn sh..." and "29 x...": the part the user needs."""
    with WpeSession(str(tmp_path), SEED, cols=30, rows=rows) as s:
        s.key("zz", delay=0.3)
        s.key(CLOSE, delay=1.6)
        s.key(ALT_Y, delay=0.8)
        assert whole in _screen(s), _screen(s)


@pytest.mark.parametrize("cols,says", [(40, "2 files have unsaved changes "), (30, "2 files are not saved ")])
def test_the_quit_box_says_a_whole_sentence_where_no_name_fits(tmp_path, cols, says):
    (tmp_path / "b.c").write_text("int x;\n")
    with WpeSession(str(tmp_path), SEED, cols=cols, rows=10, args=["b.c"]) as s:
        s.key("zz", delay=0.3)
        s.key("\033n", delay=0.4)
        s.key("yy", delay=0.3)
        s.key("\033x", delay=0.8)
        assert says in _screen(s), _screen(s)
        s.key(ESC, delay=0.8)
        assert "Quit xwpe?" not in _screen(s), _screen(s)


def test_a_no_that_gives_the_file_up_waits_for_the_words_too(tmp_path):
    with WpeSession(str(tmp_path), SEED, cols=COLS, rows=9) as s:
        _open_question(s)
        s.key(ALT_N, delay=0.8)
        assert _asking(s), "a No that gives the file up was taken before the words were read:\n" + _screen(s)


def test_esc_answers_a_cut_question_at_once(tmp_path):
    with WpeSession(str(tmp_path), SEED, cols=COLS, rows=9) as s:
        _open_question(s)
        s.key(ESC, delay=1.0)
        assert not _asking(s), "Esc did not answer the question:\n" + _screen(s)


@pytest.mark.parametrize("rows", [6, 7])
def test_where_no_row_of_the_words_fits_the_screen_says_what_it_needs(tmp_path, rows):
    with WpeSession(str(tmp_path), SEED, cols=COLS, rows=rows) as s:
        s.key("zz", delay=0.3)
        s.key(CLOSE, delay=1.6)
        s.key(ALT_Y, delay=0.8)
        assert "Needs a screen of" in _screen(s), "the screen says nothing of what it needs:\n" + _screen(s)
