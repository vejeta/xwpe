"""A question the screen cuts keeps its buttons in view, scrolls its words, and takes no yes before they were read.

Close window on a changed file asks "Do you want to save?" in a box of three rows of words and three buttons.
On a screen with nine rows the frame holds fewer rows than that: the buttons stay at the bottom, Up, Down,
PgUp and PgDn move the words above them, and the Yes waits until every row of the words was on the screen.
No, Cancel and Esc answer at once.
"""
from wpe_driver import WpeSession

SEED = "int main(void){return 0;}\n" * 5
CLOSE = "\x17"                      # Ctrl-W
DOWN = "\033[B"
ALT_Y = "\033y"
ALT_N = "\033n"
ESC = "\033"
COLS, ROWS = 40, 9
BUTTONS = ("Yes", "No", "Cancel")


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


def test_the_buttons_of_a_cut_question_are_in_view(tmp_path):
    with WpeSession(str(tmp_path), SEED, cols=COLS, rows=ROWS) as s:
        _open_question(s)


def test_a_yes_to_a_cut_question_waits_until_all_its_words_were_in_view(tmp_path):
    with WpeSession(str(tmp_path), SEED, cols=COLS, rows=ROWS) as s:
        _open_question(s)
        s.key(ALT_Y, delay=0.8)
        assert _asking(s), "a yes was taken to words that were not all in view:\n" + _screen(s)
        s.key(DOWN, delay=0.8)
        s.key(DOWN, delay=0.8)
        assert "save" in _screen(s), "the last row of the words did not come into view:\n" + _screen(s)
        s.key(ALT_Y, delay=1.0)
        assert not _asking(s), "the yes is not taken after all the words were in view:\n" + _screen(s)


def test_no_and_esc_answer_a_cut_question_at_once(tmp_path):
    for key in (ALT_N, ESC):
        folder = tmp_path / ("k%d" % ord(key[-1]))
        folder.mkdir()
        with WpeSession(str(folder), SEED, cols=COLS, rows=ROWS) as s:
            _open_question(s)
            s.key(key, delay=1.0)
            assert not _asking(s), "%r did not answer the question:\n%s" % (key, _screen(s))
