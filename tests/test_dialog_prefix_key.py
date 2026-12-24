"""The key behind a prefix is never an answer to a question.

Close window on a changed file asks "Do you want to save?".  Alt-A, Alt-Q, Ctrl-K and Ctrl-Q start keys of two
presses (the assistant's prefix, the programming keys, the WordStar block and quick keys); the key behind
one is part of it.  A y or an Enter behind them does not say yes, and a key the question does not know
(Ctrl-Q) makes the next answering key wait for a second without keys, because an answer that costs
something is not to be taken from a key that was meant for another place.
"""
import pytest
from wpe_driver import WpeSession

SEED = "int main(void){return 0;}\n" * 5
CLOSE = "\x17"                      # Ctrl-W
BUTTONS = ("Yes", "No", "Cancel")
ALT_Y = "\033y"
QUIET_S = 1.4                       # more than the second the question waits for after a key it does not know

PREFIXES = [("Alt-A", "\033a"), ("Alt-Q", "\033q"), ("Ctrl-K", "\x0b"), ("Ctrl-Q", "\x11")]
BEHIND = [("y", "y"), ("Enter", "\r")]


def _screen(s):
    return "\n".join(s.display())


def _asking(s):
    shown = _screen(s)
    return all(word in shown for word in BUTTONS)


@pytest.mark.parametrize("behind_name,behind", BEHIND, ids=[b[0] for b in BEHIND])
@pytest.mark.parametrize("prefix_name,prefix", PREFIXES, ids=[p[0] for p in PREFIXES])
def test_the_key_behind_a_prefix_does_not_answer_the_question(tmp_path, prefix_name, prefix, behind_name, behind):
    with WpeSession(str(tmp_path), SEED, cols=80, rows=24) as s:
        s.key("zz", delay=0.3)
        s.key(CLOSE, delay=1.6)
        assert _asking(s), "no question:\n" + _screen(s)
        s.key(prefix, delay=0.2)
        s.key(behind, delay=0.8)
        assert _asking(s), "%s %s answered the question:\n%s" % (prefix_name, behind_name, _screen(s))


@pytest.mark.parametrize("prefix_name,prefix", PREFIXES, ids=[p[0] for p in PREFIXES])
def test_the_key_behind_a_prefix_does_not_quit_without_saving(tmp_path, prefix_name, prefix):
    with WpeSession(str(tmp_path), SEED, cols=80, rows=24) as s:
        s.key("zz", delay=0.3)
        s.key("\033x", delay=1.6)              # Alt-X: the question about the changed file
        assert _asking(s), "no question:\n" + _screen(s)
        s.key(prefix, delay=0.2)
        s.key("n", delay=0.8)                  # No: leave without saving
        assert _asking(s), "%s n left the editor without saving:\n%s" % (prefix_name, _screen(s))


def test_a_yes_still_comes_from_the_question_after_a_quiet_second(tmp_path):
    with WpeSession(str(tmp_path), SEED, cols=80, rows=24) as s:
        s.key("zz", delay=0.3)
        s.key(CLOSE, delay=1.6)
        s.key("\x11", delay=0.2)               # Ctrl-Q: a key the question does not know
        s.key(ALT_Y, delay=QUIET_S)            # a yes within a second of it waits
        assert _asking(s), "a yes came within the second after a key the question does not know:\n" + _screen(s)
        s.key(ALT_Y, delay=1.0)
        assert not _asking(s), "the yes is not taken after a second without keys:\n" + _screen(s)
