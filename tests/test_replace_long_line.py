"""Change All answers at once in a line of 30,000 hits, whatever finds them.

A line of many rows is searched once as it stood and rewritten once, so the time
is that of the line and not of the line for each hit.  What the text must then
hold, over many small texts, is tests/test_change_all_table.py.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_replace_long_line.py
"""
import pytest

from wpe_driver import ALT, WpeSession, wait_trace

CTRL_U = "\x15"
CTRL_R = "\x12"
ENTER = "\r"
NEW_TEXT = "\033n"
NO_PROMPT = "\033p"
CHANGE_ALL = "\033a"
REGEX = "\033r"
WORDS = "\033w"
BACK = "\033b"
END_OF_TEXT = "\033[6;5~"

HITS = 30000
LINE_BYTES = 1 << 20
BOUND_S = 25.0          # a second or so; one occurrence at a time took a minute


@pytest.mark.parametrize("find,options",
                         [("foo", [WORDS]), ("fo+", [REGEX]), ("foo", []), (r"\bfo+", [REGEX, BACK]),
                          ("foo", [WORDS, BACK])],
                         ids=["whole-words", "regex", "plain", "regex-back", "whole-words-back"])
def test_change_all_of_many_hits_in_one_line_answers_at_once(tmp_path, find, options):
    unit = ("foo " + "x" * (LINE_BYTES // HITS))[: LINE_BYTES // HITS - 1] + " "
    line = unit * HITS + "\n"
    trace = str(tmp_path.parent / (tmp_path.name + ".trace"))
    with WpeSession(str(tmp_path), line, env_extra={"XWPE_UI_TRACE": trace}) as s:
        if BACK in options:
            s.key(END_OF_TEXT)
        s.menu(ALT.SEARCH, "r")
        for key in [find, NEW_TEXT, "ZZZ"] + options + [NO_PROMPT, CHANGE_ALL]:
            s.key(key)
        assert wait_trace(s, trace, "work end Change All stopped=0", tmo=BOUND_S), \
            "no answer in %.0f s" % BOUND_S
        s.key(ENTER)
        changed = line.replace("foo", "ZZZ")
        assert s.saved_text(lands=False) == changed
        s.key(CTRL_U)
        assert s.saved_text(lands=False) == line, "one Ctrl-U takes it all back"
        s.key(CTRL_R)
        assert s.saved_text(lands=False) == changed, "one Ctrl-R puts it again"
