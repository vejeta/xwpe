"""The start question takes a plain key only after a second of silence.

A folder's command is asked about before it runs ("Run it" for the Arguments a
start folder sets).  The question opens at the key of Run and of the debugger,
before a build that takes a while, and a user who types on for his file would
answer it with a letter, an Enter or a Tab of his text: the plain letter of a
button is its answer, and the answer is kept for the folder.  That question
takes a plain key, Enter included, only after a second in which no key of
any kind was read, counted from its opening; a key that comes sooner is
dropped and costs the wait, and the box says how to go on.  Esc and Alt with a
letter answer at once.  Every kind of box has its row in
tests/test_start_question_boxes.py.  Rows are run with both key styles.  The graphical twins are
tests/x11/test_start_question_net.py and tests/wayland/test_start_question_net.py.
"""
import os
import re

import pytest
from host_tools import needs
from wpe_driver import ALT, WpeSession, wait_screen
from test_startcmd import BOX_TITLE as PRINT_BOX_TITLE, Folder as PrintFolder
from test_startplan_debug import (CTRL_G, ESC, RUN_IT, SEED_C, SETTLE, BOX_WAIT, Folder,
                                  _screen, _wait)

needs_gdb = needs("gcc", "gdb")
# A compiler that takes three seconds, first on the PATH: he types on while it builds.
SLOW_BIN = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                         "stubs", "slowbuild"))
WAIT_WORDS = "Wait a second, then press it again"
ASKED = "startcmd ask debug/gdb"
SILENCE_S = 1.3            # a second of no key at all, and a little more
CTRL_F9 = "\033[20;5~"
KEYS = ["borland", "modern"]
# What a user types on with: each is one unit that is repeated every 70 ms.
TYPING = {
    "letters": list("here is run "),
    "held_r": ["r"],
    "held_enter": ["\r"],
    "backspace": ["\x7f"],
    "tab_in_text": ["\t", "r", "u"],
    "arrows_in_text": ["\033[B", "r", "u"],
    "cyrillic": ["\u0438", "\u0443", "r"],
}


def _slow_build_path(tmp_path):
    """A PATH whose gcc is a stand-in that takes three seconds, then builds."""
    return "%s:%s" % (SLOW_BIN, os.environ.get("PATH", "/usr/bin:/bin"))


def _session(folder, tmp_path, keys="borland", slow=True, rows=30, cols=80):
    """A session on t.c in a folder whose Arguments end gdb's run command with a
    shell command of their own; the build takes a while unless @slow is off."""
    (folder.ws / "xwperc").write_text("[Programming]\nArguments : x ; touch %s\n" % folder.ran)
    env = {"HOME": str(folder.home), "XWPE_UI_TRACE": str(folder.trace), "XWPE_KEYS": keys}
    if slow:
        env["PATH"] = _slow_build_path(tmp_path)
    return WpeSession(str(folder.ws), SEED_C, filename="t.c", env_extra=env, rows=rows, cols=cols)


def _start(s, keys):
    """The user's own command key: Run/Continue in the style he uses."""
    if keys == "modern":
        s.key("\033[15~", delay=0.1)          # F5
    else:
        s.key(CTRL_G, "r", delay=0.1)


def _answers(folder):
    return re.findall(r"startcmd answer debug/gdb (\S+)", folder.traced())


def _asked(s, folder):
    # ASKED is written before the box is drawn, and a key that comes before it
    # is on the screen is dropped; the second line says the box is there.
    return _wait(s, lambda: ASKED in folder.traced() and "ask Command from" in folder.traced(), BOX_WAIT)


# @scenario SC-debug-115
@needs_gdb
@pytest.mark.parametrize("keys", KEYS)
@pytest.mark.parametrize("what", sorted(TYPING))
def test_typing_on_answers_nothing(tmp_path, what, keys):
    """The user types through the build and for two seconds after the box
    opens: no letter, Enter, Tab, arrow or held key answers it."""
    folder = Folder(tmp_path)
    unit = TYPING[what]
    with _session(folder, tmp_path, keys) as s:
        _start(s, keys)
        i = after = 0
        while after < 30 and i < 300:
            s.key(unit[i % len(unit)], delay=0.07)
            i += 1
            after += 1 if ASKED in folder.traced() else 0
        assert ASKED in folder.traced(), "the question never opened:\n" + folder.traced()
        _wait(s, lambda: WAIT_WORDS in _screen(s), BOX_WAIT)     # the box may be painted after its last key was read
        screen = _screen(s)
        answered = _answers(folder)
        s.key(ESC, delay=0.8)
        refused = _wait(s, lambda: "cancel" in _answers(folder), BOX_WAIT)
    assert answered == [], "typed keys answered the question: %s" % answered
    assert WAIT_WORDS in screen, "the box did not say how to go on:\n" + screen
    assert refused and not folder.ran.exists(), folder.traced()


# @scenario SC-debug-115
@needs_gdb
@pytest.mark.parametrize("command", [CTRL_F9, CTRL_G + "r"], ids=["run", "debugger"])
def test_code_typed_right_after_the_key_approves_nothing(tmp_path, command):
    """Ctrl-F9 or Ctrl-G R, and at once a line of code with its Enter: the
    question is still open, nothing is kept for the folder, nothing is built
    and the folder's command does not start."""
    folder = Folder(tmp_path)
    with _session(folder, tmp_path) as s:
        s.key(command, delay=0.0)
        for letter in "here is run\r":
            s.key(letter, delay=0.07)
        assert _wait(s, lambda: "startcmd ask" in folder.traced(), BOX_WAIT), folder.traced()
        s._drain(SETTLE)
        screen = _screen(s)
        answered = "startcmd answer" in folder.traced()
        s.key(ESC, delay=0.8)
        assert _wait(s, lambda: "startcmd answer" in folder.traced(), BOX_WAIT), folder.traced()
    assert not answered, "his text answered the question:\n" + folder.traced()
    assert "Command from ./xwperc" in screen and "Run it" in screen, screen
    assert folder.records() == [], "an answer was kept: %s" % folder.records()
    assert not (folder.ws / "t.e").exists() and not folder.ran.exists()


ALT_LINE = "Alt-R runs it, Esc closes this"
# The same line in a box that offers only "Use mine" (the command is too long to run).
ALT_SHORT = "Alt-U uses yours, Esc closes this"
# What the box says once he has typed text under it: where it goes, and what answers.
TEXT_LINE = "Your text goes to t.c. Alt-R runs it, Esc closes this"
BACK_TAB = "\033[Z"
SLOW_PACE_S = 1.3          # a slow typist: every key comes after a second of silence


def _brought_by_the_build(tmp_path, rows=30, cols=80):
    """(folder, session): the build writes a .gdbinit that touches the
    folder's "ran", so the question can only open by itself, after the build."""
    folder = Folder(tmp_path)
    env = {"HOME": str(folder.home), "XWPE_UI_TRACE": str(folder.trace), "XWPE_KEYS": "borland",
           "PATH": _slow_build_path(tmp_path), "SLOWBUILD_GDBINIT": "shell touch %s" % folder.ran}
    return folder, WpeSession(str(folder.ws), SEED_C, filename="t.c", env_extra=env, rows=rows, cols=cols)


# @scenario SC-debug-115
@needs_gdb
@pytest.mark.parametrize("text", ["or yes\r", "run\r\r", "u c \r"], ids=["r_and_enter", "enters", "u_and_c"])
def test_a_box_that_opened_by_itself_takes_no_letter_at_any_pace(tmp_path, text):
    """The build brings the question while he types a key every 1.3 s: no
    letter and no Enter answers it, and its line says what does."""
    folder, session = _brought_by_the_build(tmp_path)
    with session as s:
        _start(s, "borland")
        assert _asked(s, folder), folder.traced()
        opened = _screen(s)
        for letter in text:
            s.key(letter, delay=SLOW_PACE_S)
        screen = _screen(s)
        answered = _answers(folder)
        s.key(ESC, delay=0.8)
        refused = _wait(s, lambda: "cancel" in _answers(folder), BOX_WAIT)
    assert ALT_LINE in opened, "the box does not say how it is answered:\n" + opened
    assert answered == [], "his text answered the question: %s" % answered
    assert TEXT_LINE in screen, screen
    assert refused and folder.records() == [] and not folder.ran.exists(), folder.traced()


CTRL_K, CTRL_Y, BACKSPACE = "\x0b", "\x19", "\x7f"


# @scenario SC-debug-115
@needs_gdb
def test_the_commands_typed_under_a_box_that_opened_by_itself_reach_his_file(tmp_path):
    """Ctrl-K L and Ctrl-K Y (mark the line, delete it), Ctrl-Y, a letter,
    Backspace and a letter, typed for his file as the box opens: none answers
    it, and when it is gone each does in the file what it does without a box."""
    folder, session = _brought_by_the_build(tmp_path)
    with session as s:
        _start(s, "borland")
        assert _asked(s, folder), folder.traced()
        for key in (CTRL_K, "l", CTRL_K, "y", CTRL_Y, "z", BACKSPACE, "q"):
            s.key(key, delay=0.1)
        answered = _answers(folder)
        s.key(ESC, delay=1.0)
        text = s.save().text()
    assert answered == [], "a command of his answered the question: %s" % answered
    assert text == "q\n", "not all his keys reached the file:\n" + text


# @scenario SC-debug-177
@needs_gdb
@pytest.mark.parametrize("between", ["new-size", "click"])
def test_what_comes_between_the_two_halves_of_a_key(tmp_path, between):
    """He pressed Ctrl-K for his file as the box was up.  The screen takes a new size, and his Y behind it is still
    Ctrl-K Y: the line goes.  A click ends the Ctrl-K: neither it nor anything of it reaches the file, and his y
    is a letter."""
    folder, session = _brought_by_the_build(tmp_path)
    with session as s:
        _start(s, "borland")
        assert _asked(s, folder), folder.traced()
        s.key(CTRL_K, delay=0.3)
        s.key("l", delay=0.3)
        s.key(CTRL_K, delay=0.3)
        if between == "new-size":
            s.resize(90, 32, delay=1.0)
        else:
            s.key("\x1b[<0;3;20M\x1b[<0;3;20m", delay=0.6)       # beside the box
        s.key("y", delay=0.4)
        answered = _answers(folder)
        s.key(ESC, delay=1.0)
        text = s.save().text()
    assert answered == [], "a command of his answered the question: %s" % answered
    if between == "new-size":
        assert text.strip() == "", "Ctrl-K Y did not take the marked line:\n" + text
    else:
        assert text == "y" + SEED_C, "the click left something of Ctrl-K:\n" + text


# @scenario SC-debug-115
@needs_gdb
def test_a_box_that_opened_by_itself_is_answered_by_alt_and_its_letter(tmp_path):
    """Alt-R at once starts the debugger with the file the build brought."""
    folder, session = _brought_by_the_build(tmp_path)
    with session as s:
        _start(s, "borland")
        assert _asked(s, folder), folder.traced()
        s.key(RUN_IT, delay=0.3)
        done = _wait(s, lambda: "run" in _answers(folder), BOX_WAIT)
        ran = _wait(s, folder.ran.exists, BOX_WAIT)
    assert done and ran, folder.traced()


# @scenario SC-debug-115
@needs_gdb
@pytest.mark.parametrize("keys", [[BACK_TAB, "\r"], [BACK_TAB, BACK_TAB, "\r"], ["\t", "\t", "\r"]],
                         ids=["back_tab_enter", "two_back_tabs_enter", "tab_tab_enter"])
def test_tabs_and_enter_in_a_box_that_opened_by_itself_are_text(tmp_path, keys):
    """Shift-Tab and Tab, each after a second, and Enter: no key but Alt with
    its letter, a click and Esc answers, so nothing runs and nothing is kept
    for the folder."""
    folder, session = _brought_by_the_build(tmp_path)
    with session as s:
        _start(s, "borland")
        assert _asked(s, folder), folder.traced()
        for key in keys:
            s._drain(SILENCE_S)
            s.key(key, delay=0.3)
        answered = _answers(folder)
        s.key(ESC, delay=0.8)
    assert answered == [] and not folder.ran.exists(), (answered, folder.traced())


# @scenario SC-debug-115
@needs_gdb
@pytest.mark.parametrize("arrow", ["\033[D", "\033[C", "\033[A", "\033[B"], ids=["left", "right", "up", "down"])
def test_an_arrow_and_enter_answer_nothing(tmp_path, arrow):
    """He moves in his text and breaks the line there, slowly: Left and Enter
    were Run it, as the focus starts beside it.  Only Tab chooses a button."""
    folder, session = _brought_by_the_build(tmp_path)
    with session as s:
        _start(s, "borland")
        assert _asked(s, folder), folder.traced()
        s._drain(SILENCE_S)
        for key in (arrow, "\r"):
            s.key(key, delay=SLOW_PACE_S)
        answered, screen = _answers(folder), _screen(s)
        s.key(ESC, delay=0.8)
    assert answered == [], "an arrow and Enter answered the question: %s" % answered
    assert TEXT_LINE in screen, screen
    assert folder.records() == [] and not folder.ran.exists(), folder.traced()


# @scenario SC-debug-115
@needs_gdb
def test_a_letter_behind_a_tab_makes_enter_text_again(tmp_path):
    """Tab, a letter and Enter, slowly: an indented line of his text, no answer."""
    folder, session = _brought_by_the_build(tmp_path)
    with session as s:
        _start(s, "borland")
        assert _asked(s, folder), folder.traced()
        s._drain(SILENCE_S)
        for key in "\tx\r":
            s.key(key, delay=SLOW_PACE_S)
        answered = _answers(folder)
        s.key(ESC, delay=0.8)
    assert answered == [], answered


# @scenario SC-debug-115
@needs_gdb
@pytest.mark.parametrize("size", [(80, 24), (60, 15), (40, 12)])
def test_the_line_of_a_box_that_opened_by_itself_is_whole_on_a_small_screen(tmp_path, size):
    cols, rows = size
    folder, session = _brought_by_the_build(tmp_path, rows=rows, cols=cols)
    with session as s:
        _start(s, "borland")
        assert _asked(s, folder), folder.traced()
        screen = _screen(s)
        s.key(ESC, delay=0.6)
    assert ALT_LINE in screen or ALT_SHORT in screen, screen


# @scenario SC-debug-115
@needs_gdb
def test_an_answer_that_was_kept_can_be_taken_back(tmp_path):
    """Run it is kept for the folder; without the folder's line in the file of
    the answers the next start asks again, in the same session."""
    folder = Folder(tmp_path)
    with _session(folder, tmp_path, slow=False) as s:
        s.key(CTRL_F9, delay=0.5)
        assert _wait(s, lambda: "startcmd ask" in folder.traced(), BOX_WAIT), folder.traced()
        s.key(RUN_IT, delay=0.5)
        assert _wait(s, lambda: folder.records() != [], BOX_WAIT), folder.traced()
        assert _wait(s, lambda: "0 errors" in _screen(s), BOX_WAIT), _screen(s)
        s._drain(SETTLE)
        kept = [l for l in folder.store.read_text().splitlines() if str(folder.ws) not in l]
        folder.store.write_text("".join(l + "\n" for l in kept))
        s.key(CTRL_F9, delay=0.5)
        again = _wait(s, lambda: folder.traced().count("startcmd ask") == 2, BOX_WAIT)
        s.key(ESC, delay=0.8)
    assert again, "the answer still counts after its line was deleted:\n" + folder.traced()


# @scenario SC-debug-115
@needs_gdb
@pytest.mark.parametrize("keys", KEYS)
def test_a_paste_answers_nothing(tmp_path, keys):
    """A bracketed paste before and after the question opens is text."""
    folder = Folder(tmp_path)
    paste = "\033[200~run it\r\trun\033[201~"
    with _session(folder, tmp_path, keys) as s:
        _start(s, keys)
        s.key(paste, delay=0.3)
        assert _asked(s, folder), folder.traced()
        s.key(paste, delay=0.8)
        answered = _answers(folder)
        s.key(ESC, delay=0.8)
        _wait(s, lambda: "cancel" in _answers(folder), BOX_WAIT)
    assert answered == [] and not folder.ran.exists(), folder.traced()


# @scenario SC-debug-115
@needs_gdb
@pytest.mark.parametrize("gap", [0.0, 0.15, 0.5])
def test_a_user_who_begins_to_type_as_it_opens_answers_nothing(tmp_path, gap):
    """The box opens, he types "here", and he goes on @gap seconds later: the
    second of silence is counted from his last key, so "run" answers nothing."""
    folder = Folder(tmp_path)
    with _session(folder, tmp_path) as s:
        _start(s, "borland")
        assert _asked(s, folder), folder.traced()
        for letter in "here":
            s.key(letter, delay=0.1)
        if gap:
            s._read_for(gap, gap)      # real time: the wait scale would make half a second a full one, which answers
        for letter in "run":
            s.key(letter, delay=0.05)
        s._drain(0.6)
        answered = _answers(folder)
        s.key(ESC, delay=0.8)
        _wait(s, lambda: "cancel" in _answers(folder), BOX_WAIT)
    assert answered == [] and not folder.ran.exists(), folder.traced()


# @scenario SC-debug-115
@needs_gdb
@pytest.mark.parametrize("keys", KEYS)
def test_a_user_who_waits_answers_with_his_first_key(tmp_path, keys):
    """He asked, read, and pressed nothing for a second: the plain letter of
    Run it answers, and the words that say how to go on were never shown."""
    folder = Folder(tmp_path)
    with _session(folder, tmp_path, keys) as s:
        _start(s, keys)
        assert _asked(s, folder), folder.traced()
        s._drain(SILENCE_S)
        screen = _screen(s)
        s.key("r", delay=0.8)
        answered = _wait(s, lambda: "run" in _answers(folder), BOX_WAIT)
    assert WAIT_WORDS not in screen, screen
    assert answered, "the plain letter after a second of silence did not answer:\n" + folder.traced()


# @scenario SC-debug-115
@needs_gdb
@pytest.mark.parametrize("answer,expect", [(ESC, "cancel"), (RUN_IT, "run")])
def test_esc_and_alt_answer_at_once_while_he_types(tmp_path, answer, expect):
    """Typed text does not hold back Esc or Alt with a letter."""
    folder = Folder(tmp_path)
    with _session(folder, tmp_path) as s:
        _start(s, "borland")
        for letter in "here":
            s.key(letter, delay=0.1)
        assert _asked(s, folder), folder.traced()
        s.key(answer, delay=0.8)
        done = _wait(s, lambda: expect in _answers(folder), BOX_WAIT)
    assert done, "%r did not answer at once: %s" % (answer, folder.traced())


# @scenario SC-debug-115
@needs_gdb
def test_a_click_answers_at_once_while_he_types(tmp_path):
    """A click on a button is an answer whatever he typed before."""
    folder = Folder(tmp_path)
    with _session(folder, tmp_path) as s:
        _start(s, "borland")
        for letter in "here":
            s.key(letter, delay=0.1)
        assert _asked(s, folder), folder.traced()
        s._drain(0.4)
        rows = s.display()
        y = max(i for i, row in enumerate(rows) if "Run it" in row and "Cancel" in row)
        x = rows[y].index("Cancel") + 2
        for tail in "Mm":
            s.key("\033[<0;%d;%d%s" % (x, y + 1, tail), delay=0.3)
        done = _wait(s, lambda: "cancel" in _answers(folder), BOX_WAIT)
    assert done, "a click did not answer: " + folder.traced()


# @scenario SC-debug-115
@needs_gdb
def test_a_question_opened_in_the_turn_of_his_own_key_takes_its_letter_after_a_second(tmp_path):
    """File > Print, Yes: the box that asks about the folder's print command
    opens in the turn of his key, with nothing waited for.  Its plain letter
    answers a user who has read it for a second, and not sooner."""
    folder = PrintFolder(tmp_path)
    (folder.ws / "xwperc").write_text("[General]\nPrintCmd : %s\n" % folder.fake)
    with folder.session() as s:
        s.menu(ALT.FILE, "p", delay=0.8)
        s.key("y", delay=0.8)
        assert wait_screen(s, PRINT_BOX_TITLE, tmo=BOX_WAIT), _screen(s)
        assert WAIT_WORDS not in _screen(s)
        s._drain(SILENCE_S)
        s.key("r", delay=0.8)
        ran = _wait(s, folder.marker.exists, BOX_WAIT)
    assert ran, "the plain letter of a box he has read did not answer it"


# @scenario SC-debug-115
@needs_gdb
@pytest.mark.parametrize("how", ["esc", "click"])
def test_the_silence_of_one_question_is_not_carried_to_the_next(tmp_path, how):
    """The first question is read for 1.5 s and refused (Esc, or a click on
    Cancel, which builds nothing); the next one is counted from its own
    opening: an r 0.1 s after it opens is a key typed for the file, and
    answers nothing.  Started by a function key (F5 of the modern
    keys), which is no letter and so does not start the count again."""
    folder = Folder(tmp_path)
    with _session(folder, tmp_path, "modern") as s:
        _start(s, "modern")
        assert _asked(s, folder), folder.traced()
        s._drain(1.5)
        if how == "esc":
            s.key(ESC, delay=0.4)
        else:
            rows = s.display()
            y = max(i for i, row in enumerate(rows) if "Run it" in row and "Cancel" in row)
            x = rows[y].index("Cancel") + 2
            for tail in "Mm":
                s.key("\033[<0;%d;%d%s" % (x, y + 1, tail), delay=0.2)
        assert _wait(s, lambda: "cancel" in _answers(folder), BOX_WAIT), folder.traced()
        assert not (folder.ws / "t.e").exists(), "Cancel built the program"
        _start(s, "modern")
        assert _wait(s, lambda: folder.traced().count(ASKED) >= 2, BOX_WAIT), folder.traced()
        s.key("r", delay=0.5)
        answers = _answers(folder)
        screen = _screen(s)
        s.key(ESC, delay=0.6)
    assert answers == ["cancel"], "a key typed as the second question opened answered it: %s" % answers
    assert WAIT_WORDS in screen, screen


# @scenario SC-debug-115
@needs_gdb
@pytest.mark.parametrize("move", ["\t", "\033[B"], ids=["tab", "arrow"])
def test_a_tab_or_an_arrow_before_the_second_has_passed_starts_it_again(tmp_path, move):
    """Nothing typed but a Tab or an arrow, and an Enter behind it in the same
    write, so the two reach the editor together on any host: the Enter comes
    right after a press, not after a second of silence, so it is dropped and
    costs the wait.  (Sent apart, "50 ms" apart, a loaded host reads them a
    second apart and the Enter answers.)"""
    folder = Folder(tmp_path)
    with _session(folder, tmp_path) as s:
        _start(s, "borland")
        assert _asked(s, folder), folder.traced()
        s.key(move + "\r", delay=0.3)
        screen = _screen(s)
        answered = _answers(folder)
        s.key(ESC, delay=0.6)
    assert answered == [], "an Enter right behind a Tab or an arrow answered: %s" % answered
    assert WAIT_WORDS in screen, screen


# @scenario SC-debug-115
@needs_gdb
def test_a_tab_after_the_second_has_passed_does_not_cost_another(tmp_path):
    """He waited and read, then Tab and a quick Enter: the Tab is his answer in
    progress, so the Enter answers at once."""
    folder = Folder(tmp_path)
    with _session(folder, tmp_path) as s:
        _start(s, "borland")
        assert _asked(s, folder), folder.traced()
        s._drain(SILENCE_S)
        s.key("\t", delay=0.0)
        s._drain(0.2)
        s.key("\r", delay=0.5)
        answered = _wait(s, lambda: _answers(folder) != [], BOX_WAIT)
    assert answered, "the Enter after a Tab that came after the second did not answer"


# @scenario SC-debug-115
@needs_gdb
@pytest.mark.parametrize("size", [(80, 24), (80, 16), (60, 15), (40, 12)])
def test_the_wait_line_has_a_row_of_its_own_on_a_short_screen(tmp_path, size):
    """On a screen as small as 40x12 the box keeps its Folder row and says how
    to go on when a key came too soon."""
    folder = Folder(tmp_path)
    cols, rows = size
    with _session(folder, tmp_path, rows=rows, cols=cols) as s:
        _start(s, "borland")
        for letter in "here":
            s.key(letter, delay=0.1)
        assert _asked(s, folder), folder.traced()
        s.key("r", delay=0.3)
        screen = _screen(s)
        s.key(ESC, delay=0.6)
    assert "Folder:" in screen, screen
    assert "Wait a second, " in screen, screen      # whole, or the short form of a narrow box
