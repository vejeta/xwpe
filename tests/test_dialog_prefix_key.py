"""The key behind a prefix is never an answer to a question.

Close window on a changed file asks "Do you want to save?".  Alt-A, Alt-Q, Ctrl-K and Ctrl-Q start keys of two
presses (the assistant's prefix, the programming keys, the WordStar block and, not under wpe, quick keys);
the key behind one is part of it.  A y or an Enter behind them does not say yes, and a key the question does not know
(Ctrl-Q) makes the next answering key wait for a second without keys, because an answer that costs
something is not to be taken from a key that was meant for another place.

The same holds for the assistant's "Send this prompt to the AI?" (the mock backend) and for the File
Manager's "Remove File:".
"""
import os

import pytest

from build_config import requires
from test_ai_prompt_popup_contracts import AGENT_TITLE, ALT_M, _env, _open_popup, _trace
from test_file_manager_copy import ALT_R, PROMPT_ASK_REMOVE, _open_files_panel, _seed, _typed
from wpe_driver import WpeSession

SEND = "Send this prompt to the AI?"
REMOVE = "Remove File:"

SEED = "int main(void){return 0;}\n" * 5
CLOSE = "\x17"                      # Ctrl-W
BUTTONS = ("Yes", "No", "Cancel")
ALT_Y = "\033y"
QUIT_S = 20
QUIET_S = 1.4                       # more than the second the question waits for after a key it does not know

PREFIXES = [("Alt-A", "\033a"), ("Alt-Q", "\033q"), ("Ctrl-K", "\x0b"), ("Ctrl-Q", "\x11")]
BEHIND = [("y", "y"), ("Enter", "\r")]
# How long he waits after the first key.  Alt-A, Alt-Q and Ctrl-K pair with the next key however long he
# takes; Ctrl-Q starts no pair under wpe and is a key the question does not know, which holds for a second.
PAUSE = {"Alt-A": QUIET_S, "Alt-Q": QUIET_S, "Ctrl-K": QUIET_S, "Ctrl-Q": 0.2}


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
        s.key(prefix, delay=PAUSE[prefix_name])
        s.key(behind, delay=0.8)
        assert _asking(s), "%s %s answered the question:\n%s" % (prefix_name, behind_name, _screen(s))


@pytest.mark.parametrize("prefix_name,prefix", PREFIXES, ids=[p[0] for p in PREFIXES])
def test_the_key_behind_a_prefix_does_not_quit_without_saving(tmp_path, prefix_name, prefix):
    with WpeSession(str(tmp_path), SEED, cols=80, rows=24) as s:
        s.key("zz", delay=0.3)
        s.key("\033x", delay=1.6)              # Alt-X: the question about the changed file
        assert _asking(s), "no question:\n" + _screen(s)
        s.key(prefix, delay=PAUSE[prefix_name])
        s.key("n", delay=0.8)                # No: leave without saving
        assert _asking(s), "%s n left the editor without saving:\n%s" % (prefix_name, _screen(s))


def _two_changed_files(s):
    s.key("zz", delay=0.3)
    s.key("\033f", delay=0.4)
    s.key("n", delay=0.8)                      # File > New: a second window
    s.key("yy", delay=0.3)


def test_the_alt_letter_of_a_button_is_the_button_even_where_it_is_a_prefix_elsewhere(tmp_path):
    """Alt-Q is the prefix of the programming keys and the letter of "Quit without saving"."""
    with WpeSession(str(tmp_path), SEED, cols=80, rows=24) as s:
        _two_changed_files(s)
        s.key("\033x", delay=1.6)
        assert "Quit without saving" in _screen(s), "no quit question:\n" + _screen(s)
        s.key("\033q", delay=0.0)
        assert s.ended_within(QUIT_S) == 0, "Alt-Q did not take the button"


def test_an_esc_behind_a_prefix_is_the_end_of_the_prefix_and_the_next_esc_is_cancel(tmp_path):
    with WpeSession(str(tmp_path), SEED, cols=80, rows=24) as s:
        s.key("zz", delay=0.3)
        s.key(CLOSE, delay=1.6)
        assert _asking(s), "no question:\n" + _screen(s)
        s.key("\033a", delay=0.2)
        s.key("\033", delay=0.8)               # Esc behind the prefix is the end of the prefix, as everywhere
        s.key("\033", delay=0.8)               # and this Esc is Cancel
        assert not _asking(s), "the question did not take Cancel after the prefix and its Esc:\n" + _screen(s)


def test_a_yes_still_comes_from_the_question_after_a_quiet_second(tmp_path):
    with WpeSession(str(tmp_path), SEED, cols=80, rows=24) as s:
        s.key("zz", delay=0.3)
        s.key(CLOSE, delay=1.6)
        s.key("\x11", delay=0.2)               # Ctrl-Q: a key the question does not know
        s.key(ALT_Y, delay=QUIET_S)            # a yes within a second of it waits
        assert _asking(s), "a yes came within the second after a key the question does not know:\n" + _screen(s)
        s.key(ALT_Y, delay=1.0)
        assert not _asking(s), "the yes is not taken after a second without keys:\n" + _screen(s)


@requires("enable-ai")
@pytest.mark.parametrize("behind_name,behind", BEHIND, ids=[b[0] for b in BEHIND])
@pytest.mark.parametrize("prefix_name,prefix", PREFIXES, ids=[p[0] for p in PREFIXES])
def test_the_key_behind_a_prefix_does_not_send_the_prompt(tmp_path, prefix_name, prefix, behind_name, behind):
    """The question of the assistant's composer, reached as a user does: the agent task, some text, Esc."""
    with WpeSession(str(tmp_path), SEED, filename="a.c", env_extra=_env(tmp_path)) as s:
        _open_popup(s, "g", AGENT_TITLE)
        s.key(ALT_M, delay=1.2)                # several lines: here Esc asks before anything goes
        s.key("seed text", delay=0.3)
        s.key("\033", delay=1.6)
        assert SEND in _screen(s), "no question:\n" + _screen(s)
        s.key(prefix, delay=PAUSE[prefix_name])
        s.key(behind, delay=0.8)
        assert SEND in _screen(s), "%s %s answered the question:\n%s" % (prefix_name, behind_name, _screen(s))
        assert "task=" not in _trace(tmp_path), "the prompt was sent:\n" + _trace(tmp_path)


@pytest.mark.parametrize("behind_name,behind", BEHIND, ids=[b[0] for b in BEHIND])
@pytest.mark.parametrize("prefix_name,prefix", PREFIXES, ids=[p[0] for p in PREFIXES])
def test_the_key_behind_a_prefix_does_not_delete_the_file(tmp_path, prefix_name, prefix, behind_name, behind):
    """The File Manager with its delete question switched on asks "Remove File:"."""
    wd = str(tmp_path)
    _seed(wd, PROMPT_ASK_REMOVE, {"dst.txt": "ORIGINAL\n"})
    with WpeSession(wd, "int main;\n", cols=80, rows=24, wait=1.5) as s:
        _open_files_panel(s)
        _typed(s, "dst.txt")
        s.key(ALT_R, delay=1.6)
        assert REMOVE in _screen(s), "no question:\n" + _screen(s)
        s.key(prefix, delay=PAUSE[prefix_name])
        s.key(behind, delay=0.8)
        assert REMOVE in _screen(s), "%s %s answered the question:\n%s" % (prefix_name, behind_name, _screen(s))
        assert os.path.exists(os.path.join(wd, "dst.txt")), "the file was deleted"
