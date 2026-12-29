"""A text longer than its field moves only as far as the caret needs.

End used to show an empty field with the caret in its first column, and typing past the right edge emptied the
field again and again: the user could not see the words he was adding to.  Now the end of the text stands at
the field's right edge, typing moves it a character at a time, and Backspace brings the hidden part back.
"""
import pytest

from build_config import requires
from wpe_driver import ALT, WpeSession, wait_until

HOME, END, LEFT = "\033[H", "\033[F", "\033[D"
BACKSPACE = "\x7f"
ESC = "\033"
PLAIN = "".join("%02d%s" % (i, chr(ord("a") + i % 26)) for i in range(60))      # 180 columns, no part of it twice
WIDE = "".join(chr(0x4E00 + i) for i in range(70))                             # 140 columns, two a character
SEEN = 8              # the characters before the caret that must stand in the narrowest field
TYPED = {PLAIN: 60, WIDE: 40}            # the Find field holds 128 bytes, 42 characters of three
TAKEN_BACK = 24


def _find(s):
    s.key(ALT.SEARCH, delay=0.4)
    s.key("f", delay=0.8)


def _task(s):
    s.key(ALT.AI, delay=0.5)
    s.key("g", delay=0.8)


AI = requires("enable-ai")
BOXES = [pytest.param(_find, 120, id="find-120"), pytest.param(_find, 60, id="find-60"),
         pytest.param(_task, 120, id="task-120", marks=AI), pytest.param(_task, 60, id="task-60", marks=AI),
         pytest.param(_task, 40, id="task-40", marks=AI)]


def _open(tmp_path, box, cols, rows=24):
    s = WpeSession(str(tmp_path), "int a;\n", filename="t.c", cols=cols, rows=rows, wait=1.5,
                   env_extra={"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_MOCK_REPLY": "DONE ok"})
    s.__enter__()
    box(s)
    return s


def _packed(s):
    """The screen's rows without blanks: a character of two columns leaves a blank cell behind it."""
    return ["".join(r.split()) for r in s.display(drain=0)]


def _shows(s, part, why):
    assert wait_until(s, lambda: any(part in r for r in _packed(s)), 5, what=why), \
        "%s: %r is not in the field\n%s" % (why, part, "\n".join(s.display(drain=0)))


# @scenario SC-dialog-field-long-01
@pytest.mark.parametrize("text", [PLAIN, WIDE], ids=["plain", "wide"])
@pytest.mark.parametrize("box,cols", BOXES)
def test_the_letters_before_the_caret_stay_in_sight(tmp_path, box, cols, text):
    end = TYPED[text]
    s = _open(tmp_path, box, cols)
    try:
        s.key(text[:end - TAKEN_BACK], delay=0.4)
        for i in range(end - TAKEN_BACK, end):
            s.key(text[i], delay=0.05)
            _shows(s, text[i + 1 - SEEN:i + 1], "typing character %d" % (i + 1))
        s.key(HOME, delay=0.3)
        _shows(s, text[:SEEN], "Home")
        s.key(END, delay=0.3)
        _shows(s, text[end - SEEN:end], "End")
        for left in range(end - 1, end - TAKEN_BACK - 1, -1):
            s.key(BACKSPACE, delay=0.05)
            _shows(s, text[left - SEEN:left], "Backspace to %d characters" % left)
        for _ in range(3):
            s.key(LEFT, delay=0.1)
        _shows(s, text[left - SEEN:left], "Left inside what is shown moves the caret alone")
        s.key(ESC, delay=0.3)
    finally:
        s.__exit__(None, None, None)


# @scenario SC-dialog-field-long-02
@pytest.mark.parametrize("box,cols", [pytest.param(_find, 60, id="find-60"), pytest.param(_task, 60, id="task-60", marks=AI),
                                      pytest.param(_task, 44, id="task-44", marks=AI)])
def test_a_smaller_screen_keeps_the_letters_before_the_caret(tmp_path, box, cols):
    """At 44 columns the box of the task is narrower than its fields are made."""
    s = _open(tmp_path, box, 120)
    try:
        s.key(PLAIN[:60], delay=0.6)
        s.resize(cols, 24)
        s._drain(1.0)
        _shows(s, PLAIN[60 - SEEN:60], "the field on the smaller screen")
        s.key("ZZ", delay=0.4)
        _shows(s, PLAIN[62 - SEEN:60] + "ZZ", "typing goes on")
        s.key(HOME, delay=0.3)
        _shows(s, PLAIN[:SEEN], "Home")
        s.key(END, delay=0.3)
        _shows(s, PLAIN[62 - SEEN:60] + "ZZ", "End")
        row, col = s.screen.cursor.y, s.screen.cursor.x
        assert s.display(drain=0)[row][:col].endswith("ZZ"), "the caret is not behind the text"
        s.key("Y", delay=0.3)
        _shows(s, PLAIN[63 - SEEN:60] + "ZZY", "typing goes on after End")
        if box is _task:
            assert any("Prompt (Enter/Alt-S" in r for r in s.display(drain=0)), \
                "the box does not say what its field is for\n" + "\n".join(s.display(drain=0))
        s.key(ESC, delay=0.3)
    finally:
        s.__exit__(None, None, None)
