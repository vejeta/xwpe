"""The editor's own lines in Messages, beside the assistant's pane at 80x24.

Messages is 38 columns wide and a few rows high there.  A long line goes on
in the next row, and what an answer came to (a file that was not put back, a
commit that was not made) is in sight when the editor has finished speaking,
also when the review stands below it again.  A row of a list that takes two
rows jumps from both.
"""
import re

import pytest
from build_config import requires
from host_tools import needs
from gui_owner import REVERT_ALL_DONE, REVIEW_SETTLED, trace_text
from test_ai_changeset import (ALT_T, ENTER_KEY, ESC, NOT_HIS_FILE, ORIG, TEN_CHANGED, TWENTY,
                               _cursor_line, _git_commit, _git_repo)
from wpe_driver import (ALT, OwnWaySession, pane_logical_lines, pane_rows_drawn, wait_box_keys, wait_settled,
 wait_trace, wait_until)

pytestmark = [requires("enable-ai"), needs("git")]

SIZE = {"cols": 80, "rows": 24}
ALT_A_O = (ALT.AI, "o")
NOT_PUT_BACK = "1 file not put back"
HEADER = "=== AI changeset"
# Too long for one row of Messages beside the pane, with its line and counts.
LONG_NAMES = ("a_source_with_a_long_name_for_it.c", "b_source_with_a_long_name_for_it.c")
FIRST_IN_A_TITLE = " a_source_with_"         # a narrow window cuts the middle out of the name in its title
CHANGED_LINE = 10
F6 = "\033[17~"
LEFT = 0
HOME, SHIFT_DOWN, CTRL_HOME = "\033[H", "\033[1;2B", "\033[1;5H"
COPY, PASTE = "\x03", "\x16"


def _env(tmp_path, reply, **more):
    return {"XWPE_AI_ENABLE": "1", "XWPE_AI_BACKEND": "mock", "XWPE_AI_MOCK_REPLY": reply,
            "XWPE_AI_POLICY": "auto", "XWPE_AI_TRACE": str(_trace(tmp_path)),
            "XDG_STATE_HOME": str(tmp_path.parent / (tmp_path.name + ".state")), **more}


def _trace(tmp_path):
    return tmp_path.parent / (tmp_path.name + ".trace")


def _run_to_the_review(s, tmp_path):
    """Give the run its task, and open its review as he does: Alt-A O."""
    s.key(ALT.AI)
    s.key("g")
    s.key("change it")
    s.key("\r", delay=1.0)
    assert wait_trace(s, _trace(tmp_path), "question waits for the user", 60), trace_text(_trace(tmp_path))
    _open_review(s, tmp_path)


def _open_review(s, tmp_path):
    for key in ALT_A_O:
        s.key(key, delay=0.3)
    wait_box_keys(s, _trace(tmp_path), REVIEW_SETTLED)


def _messages(s):
    return [r.rstrip() for r in pane_rows_drawn(s, "Messages")]


def _in_sight(s, words):
    """Messages once @words stand in it, whole in one of its lines."""
    wait_settled(s, lambda: any(words in line for line in pane_logical_lines(_messages(s), [words])), 10,
                 what="%r in Messages" % words)
    rows = _messages(s)
    assert any(words in line for line in pane_logical_lines(rows, [words])), \
        "Messages does not show %r:\n%s" % (words, "\n".join(rows))
    return rows


def _press_and_release(at):
    return "".join("\033[<%d;%d;%d%s" % (LEFT, at[0] + 1, at[1] + 1, end) for end in "Mm")


def _click(s, at):
    s.key(_press_and_release(at), delay=0.2)


def _row_on_screen(s, words, below=0):
    """The cell where @words begin in Messages, @below rows further down."""
    for y, row in enumerate(s.display()):
        if row.startswith("x" + words):          # the window's frame, then the row
            return 1, y + below
    raise AssertionError("%r is not on the screen:\n%s" % (words, "\n".join(s.display())))


def test_what_was_not_put_back_is_in_sight_then_and_above_the_review_that_opens_again(tmp_path):
    """r cannot write the file: the count stands in Messages when the editor has finished.  He opens the review
    again: its rows and its keys are more than Messages shows, and the count is the first thing he reads."""
    t = tmp_path / "t.c"
    reply = "TOOL write_file %s\nint main(void){return 99;}\n@@END@@TURN@@DONE rewrote it" % t
    with OwnWaySession(str(tmp_path), ORIG, env_extra=_env(tmp_path, reply, **NOT_HIS_FILE), **SIZE) as s:
        _run_to_the_review(s, tmp_path)
        t.chmod(0o444)
        s.key("r", delay=0.5)
        assert wait_trace(s, _trace(tmp_path), REVERT_ALL_DONE, 30), trace_text(_trace(tmp_path))
        _in_sight(s, NOT_PUT_BACK)
        _open_review(s, tmp_path)
        rows = _in_sight(s, NOT_PUT_BACK)
    assert "return 99" in t.read_text(), "the file went back after all"
    first = next(r for r in rows if r)
    assert NOT_PUT_BACK in first, "the count is not the first row:\n" + "\n".join(rows)
    assert any(HEADER in r for r in rows), "the review is not below it:\n" + "\n".join(rows)


def test_the_answer_that_made_no_commit_is_in_sight_above_the_review_shown_again(tmp_path):
    """Esc at the commit message: the review comes back, and its first row says that nothing was committed."""
    _git_repo(tmp_path)
    reply = "TOOL write_file %s\nint main(void){return 99;}\n@@END@@TURN@@DONE rewrote it" % (tmp_path / "t.c")
    who = {"GIT_AUTHOR_NAME": "t", "GIT_AUTHOR_EMAIL": "t@t", "GIT_COMMITTER_NAME": "t", "GIT_COMMITTER_EMAIL": "t@t"}
    with OwnWaySession(str(tmp_path), ORIG, env_extra=_env(tmp_path, reply, **who), **SIZE) as s:
        _run_to_the_review(s, tmp_path)
        s.key("c", delay=0.8)
        assert wait_until(s, lambda: "Commit message" in "\n".join(s.display(drain=0)), 30,
                          what="the commit message's dialog"), "\n".join(s.display())
        opened = trace_text(_trace(tmp_path)).count(REVIEW_SETTLED)
        s.key(ESC, delay=0.8)
        assert wait_until(s, lambda: trace_text(_trace(tmp_path)).count(REVIEW_SETTLED) > opened, 30,
                          what="the review again"), trace_text(_trace(tmp_path))
        rows = _in_sight(s, "[AI] not committed")
    assert next(r for r in rows if r).startswith("[AI] not committed"), "\n".join(rows)


def _two_long_rows(tmp_path):
    """A run that changes line ten of two files, whose rows take two rows each; the mock's reply for it."""
    _git_repo(tmp_path)
    for name in LONG_NAMES:
        (tmp_path / name).write_text(TWENTY)
    _git_commit(tmp_path, "two files")
    steps = ["TOOL write_file %s\n%s@@END" % (tmp_path / name, TEN_CHANGED) for name in LONG_NAMES]
    return "@@TURN@@".join(steps + ["DONE changed two files"])


def _bring_messages_to_the_front(s):
    """F6 until the zoom and close buttons stand in the title of Messages, not in the pane's beside it."""
    for _ in range(6):
        if any(re.search(r"Messages q+\dq □", row) for row in s.display()):
            return
        s.key(F6, delay=0.3)
    raise AssertionError("Messages does not come to the front:\n" + "\n".join(s.display()))


def _by_enter(s):
    _bring_messages_to_the_front(s)
    _click(s, _row_on_screen(s, LONG_NAMES[0], below=1))
    s.key(ENTER_KEY, delay=0.8)


def _by_double_click(s):
    """Both clicks in one write: a delay between them is stretched on a slow machine, and makes two clicks of them."""
    s.key(_press_and_release(_row_on_screen(s, LONG_NAMES[0], below=1)) * 2, delay=0.8)


def _by_alt_t(s):
    s.key(ALT_T, delay=0.8)


@pytest.mark.parametrize("jump", [_by_alt_t, _by_enter, _by_double_click], ids=["alt-t", "enter", "double-click"])
def test_a_row_of_the_review_that_takes_two_rows_jumps_from_both(tmp_path, jump):
    """The first file's row goes on in a second one.  Enter and a double click there open the first file, at the line
    the row names, as Alt-T does, and not the last one of the list."""
    with OwnWaySession(str(tmp_path), ORIG, env_extra=_env(tmp_path, _two_long_rows(tmp_path)), cols=80, rows=40) as s:
        _run_to_the_review(s, tmp_path)
        rows = _messages(s)
        at = next(i for i, r in enumerate(rows) if r.startswith(LONG_NAMES[0]))
        assert not rows[at].endswith("-1") and "+1 -1" in rows[at] + rows[at + 1], "\n".join(rows)
        s.key("a", delay=0.8)
        jump(s)
        opened = wait_until(s, lambda: any("✕" in row and FIRST_IN_A_TITLE in row for row in s.display(drain=0)), 15,
                            what="the first file in front")
        screen = s.display()
    assert opened, "\n".join(screen)
    assert _cursor_line(screen) == CHANGED_LINE, "\n".join(screen)


WIDE, NARROW = 150, 80
REVIEW_KEYS = ("a = keep", "Esc = later")


def _first_row_at(s):
    """The rows of Messages, and which of them the first file's row begins at."""
    rows = _messages(s)
    return rows, next((i for i, r in enumerate(rows) if r.startswith(LONG_NAMES[0])), -1)


def _takes_rows(s, count):
    """Does the first file's row, whole to its counts, take @count rows?"""
    rows, at = _first_row_at(s)
    return at >= 0 and "+1 -1" in "".join(rows[at:at + count]) and (count == 1 or "+1 -1" not in rows[at])


def _wide_review(tmp_path):
    return OwnWaySession(str(tmp_path), ORIG, env_extra=_env(tmp_path, _two_long_rows(tmp_path)), cols=WIDE, rows=40)


def test_rows_written_wide_are_whole_when_messages_gets_narrow_and_one_again_when_wide(tmp_path):
    """The review stands in a wide Messages with its question open.  The terminal gets narrower: each row goes on in
    a second one and the question shows its keys, which answer; wider again, each is one row."""
    with _wide_review(tmp_path) as s:
        _run_to_the_review(s, tmp_path)
        assert _takes_rows(s, 1), "\n".join(_messages(s))
        s.resize(NARROW, 40)
        assert wait_until(s, lambda: _takes_rows(s, 2), 15, what="the row in two"), "\n".join(s.display())
        for words in REVIEW_KEYS:
            assert words in "\n".join(_messages(s)), words + " is not in sight:\n" + "\n".join(s.display())
        s.resize(WIDE, 40)
        assert wait_until(s, lambda: _takes_rows(s, 1), 15, what="the row in one"), "\n".join(s.display())
        s.resize(NARROW, 40)
        s.key("a", delay=0.8)
        assert "a = keep" not in s.display()[-1], "the answer was not taken:\n" + "\n".join(s.display())


@pytest.mark.parametrize("name", LONG_NAMES, ids=["first", "second"])
def test_enter_on_a_row_wrapped_again_goes_to_the_change_of_that_row(tmp_path, name):
    """The list was written in a wide Messages.  In a narrow one the second file's row begins lower than it did:
    Enter there, on the rest of the row, opens the second file and not the first."""
    with _wide_review(tmp_path) as s:
        _run_to_the_review(s, tmp_path)
        s.key("a", delay=0.8)
        s.resize(NARROW, 40)
        assert wait_until(s, lambda: _takes_rows(s, 2), 15, what="the row in two"), "\n".join(s.display())
        _bring_messages_to_the_front(s)
        _click(s, _row_on_screen(s, name, below=1))
        s.key(ENTER_KEY, delay=0.8)
        title = " " + name[:len(FIRST_IN_A_TITLE) - 1]
        opened = wait_until(s, lambda: any("✕" in row and title in row for row in s.display(drain=0)), 15,
                            what="the file of that row in front")
        screen = s.display()
    assert opened, "\n".join(screen)
    assert _cursor_line(screen) == CHANGED_LINE, "\n".join(screen)


def test_what_he_marked_and_the_row_on_top_stay_over_another_width(tmp_path):
    """He marks a row of a wide Messages from its top, and the terminal gets narrower, wider and narrower: the row on
    top stays on top each time, and what he copies then is the row he marked, whole and nothing more."""
    with _wide_review(tmp_path) as s:
        _run_to_the_review(s, tmp_path)
        s.key("a", delay=0.8)
        _bring_messages_to_the_front(s)
        s.key(CTRL_HOME, delay=0.4)
        top = _messages(s)[0][:20]
        _click(s, _row_on_screen(s, LONG_NAMES[0]))
        s.key(HOME, delay=0.3)
        s.key(SHIFT_DOWN, delay=0.3)
        for cols, rows in ((NARROW, 2), (WIDE, 1), (NARROW, 2)):
            s.resize(cols, 40)
            assert wait_until(s, lambda: _takes_rows(s, rows), 15, what="the row in %d" % rows), "\n".join(s.display())
            assert _messages(s)[0].startswith(top), "\n".join(s.display())
        s.key(COPY, delay=0.5)
        s.key("\0331", delay=0.8)            # Alt-1: his file
        s.key(PASTE, delay=0.5)
        said = s.saved_text()
    assert re.search(r"^%s:%d: *\[AI\] \+1 -1" % (re.escape(LONG_NAMES[0]), CHANGED_LINE), said, re.M), said
    assert LONG_NAMES[1] not in said, said


def test_a_line_that_takes_two_rows_is_copied_as_one(tmp_path):
    """He marks the two rows of a list row, copies, and pastes in his file: one line, with no break in it."""
    with OwnWaySession(str(tmp_path), ORIG, env_extra=_env(tmp_path, _two_long_rows(tmp_path)), cols=80, rows=40) as s:
        _run_to_the_review(s, tmp_path)
        s.key("a", delay=0.8)
        _bring_messages_to_the_front(s)
        x, y = _row_on_screen(s, LONG_NAMES[0])
        _click(s, (x, y))
        s.key(HOME, delay=0.3)
        s.key(SHIFT_DOWN, delay=0.3)
        s.key(SHIFT_DOWN, delay=0.3)
        s.key(COPY, delay=0.5)
        s.key("\0331", delay=0.8)            # Alt-1: his file
        s.key(PASTE, delay=0.5)
        said = s.saved_text()
    assert re.search(r"^%s:%d: *\[AI\] \+1 -1" % (re.escape(LONG_NAMES[0]), CHANGED_LINE), said, re.M), said
