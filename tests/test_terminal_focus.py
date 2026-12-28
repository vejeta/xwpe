"""The terminal says when the keyboard comes to its window (xterm mode 1004), and the editor counts from there.

A question of the assistant came while he was in another window; the y he had begun there is no answer.  Under X11
and Wayland the same is held by test_ai_question_focus.py.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_terminal_focus.py
"""
import pytest

import gui_owner
import terminfo
from build_config import requires
from host_tools import needs
from test_ai_question_two_keys import QUESTIONS, Asked
from wpe_driver import WpeSession

CAME, LEFT = "\x1b[I", "\x1b[O"
ASKED = b"\x1b[?1004h"
SECOND_S = 1.4


# @scenario SC-term-focus-01
@requires("enable-ai")
@pytest.mark.wpe_row_budget(150)
@pytest.mark.parametrize("kind", QUESTIONS)
def test_a_y_right_after_he_came_back_is_no_answer(tmp_path, kind):
    """The question stood there for long, but he was elsewhere: it has its second from when he is back."""
    q = Asked(tmp_path, kind, **{gui_owner.KEEP_ANSWER_SILENCE: "1"})
    with q.ws.start() as s:
        q.opens(s)
        s.key(LEFT, delay=SECOND_S)
        s.key_at_his_pace(CAME, pace=0.2)
        s.key("y", delay=SECOND_S)
        assert q.answer() is None, "it answered %s:\n" % q.answer() + q.ws.trace()[-1200:]
        s.key("y", delay=0.3)
        q.says(s, "yes")


# @scenario SC-term-focus-02
def test_the_reports_are_no_keys(tmp_path):
    """Between two letters, behind an Esc and in a dialog: the text has the letters, the Esc closes the dialog."""
    with WpeSession(str(tmp_path), "one\n") as s:
        assert ASKED in bytes(s.raw), "the terminal was not asked"
        for part in ("a", LEFT, CAME, "b", CAME, "c"):
            s.key(part, delay=0.1)
        s.key("\x1bOR", delay=0.6)                 # F3: the File Manager
        s.key("\x1b" + LEFT, delay=0.6)            # his Esc, and he left at once
        s.key(CAME + "d", delay=0.4)
        assert s.saved_text().startswith("abcdone"), s.saved_text()


def _page_up_is_the_report(source):
    """The entry of a console whose Page Up is ESC [ I and that knows no focus reports."""
    lines = [", ".join(c for c in line.split(", ") if not c.strip().startswith(("kpp=", "kxIN=", "kxOUT=")))
             for line in source.split("\n") if not line.startswith("#")]
    return "\n".join(line.rstrip() if line.rstrip().endswith(",") else line.rstrip() + "," for line in lines
                     if line.strip()) + "\n\tkpp=\\E[I,\n"


# @scenario SC-term-focus-03
@needs("infocmp", "tic")
def test_page_up_stays_page_up_where_it_is_the_same_sequence(tmp_path):
    """On an SCO or an old FreeBSD console ESC [ I is Page Up: such a terminal is not asked, and the key scrolls."""
    database = terminfo.private_database(tmp_path / "console", edit=_page_up_is_the_report)
    text = "".join("line %d\n" % i for i in range(1, 120))
    with WpeSession(str(tmp_path), text, env_extra=terminfo.environment(database)) as s:
        assert ASKED not in bytes(s.raw), "a console whose key it is was asked for the reports"
        s.key("\x1b[6~", delay=0.4)
        s.key("\x1b[6~", delay=0.4)
        assert "line 1 " not in "\n".join(s.display()), "\n".join(s.display())
        s.key(CAME, delay=0.4)
        s.key(CAME, delay=0.4)
        assert "line 1 " in "\n".join(s.display()), "\n".join(s.display())
