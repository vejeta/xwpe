"""A background job never opens a question over what the user is typing.

A box reads keys, so it opens from the user's own key or between two keys.  A
question asked inside a callback is not shown: its caller is told Esc, and a
notice between two keys says what would have been asked and to do it again.
The rows ask it through the callback-says seam (XWPE_TEST_FAULT=callback-says:
3@k, see we_testseam.h), as test_callback_says.py does for errors.  A dialog
opened by a dialog's button is the user's own key and opens as before.

Run: WPE_BIN=$PWD/wpe tests/.venv/bin/python -m pytest -q tests/test_question_not_asked.py
"""
import os

from host_tools import needs
from test_callback_says import (BOX, ESC, F4, SAID, TURN_NOTICE, UNDER_CALLBACK, UNDER_REPLAY, close_box,
                                editor)
from test_startplan import Folder
from wpe_driver import ALT, wait_screen, wait_until

NOT_ASKED = "question not asked"
ANSWERED_ESC = "test callback says kind=3 answer=27"
SAYS_WHAT = "Not asked, the editor was busy. Do it again."
WAIT_S = 20
FIND_TITLE = "Text to Find"
SECOND_BOX = "modal enter depth=2"
F9 = "\033[20~"


def _screen(s):
    return "\n".join(s.display(drain=0.3))


def _answered(s, desk):
    assert wait_until(s, lambda: ANSWERED_ESC in desk.text(), WAIT_S, what="the seam's answer"), desk.text()


def _told_at_the_turn(s, desk):
    """The notice is up, says what to do and what was asked, and nothing opened in the callback."""
    assert wait_screen(s, "Do it again", tmo=WAIT_S), "no notice:\n" + _screen(s)
    screen = _screen(s)
    trace = desk.text()
    assert "Not asked, the editor was busy" in screen and SAID in screen, screen
    assert trace.index(NOT_ASKED) < trace.index(TURN_NOTICE), trace
    assert UNDER_CALLBACK not in trace and UNDER_REPLAY not in trace, trace


# @scenario SC-callback-says-40
def test_a_question_asked_by_a_callback_is_not_shown_and_a_notice_says_so(tmp_path):
    """No key pressed: no question box opens, the caller is told Esc, and the
    notice between two keys names the question."""
    s, desk = editor(tmp_path, "callback-says:3@1")
    with s:
        s.owned.expect_not_asked()
        desk.ask()
        _answered(s, desk)
        before_notice = desk.text().split(TURN_NOTICE)[0]
        assert BOX not in before_notice and "modal enter" not in before_notice, before_notice
        _told_at_the_turn(s, desk)
        close_box(s, desk)


# @scenario SC-callback-says-44
def test_a_dialog_opened_by_a_callback_is_not_shown_and_a_notice_names_it(tmp_path):
    """A box that is no message box, asked for by a background job: it does not
    open, its caller is told Esc, and the notice gives its title."""
    s, desk = editor(tmp_path, "callback-says:14@1")
    with s:
        s.owned.expect_not_asked()
        desk.ask()
        assert wait_until(s, lambda: "test callback says kind=14" in desk.text(), WAIT_S,
                          what="the seam"), desk.text()
        assert "test callback says kind=14 answer=27" in desk.text(), desk.text()
        assert wait_screen(s, "was not shown", tmo=WAIT_S), _screen(s)
        screen = _screen(s)
        assert '"said by a dialog" was not shown' in screen, screen
        close_box(s, desk)


# @scenario SC-callback-says-41
def test_a_question_asked_under_a_dialog_takes_none_of_its_keys(tmp_path):
    """With Find open, the callback's question does not open: what is typed
    goes into Find's field, and the notice comes after Find closes."""
    s, desk = editor(tmp_path, "callback-says:3@3")
    with s:
        s.owned.expect_not_asked()
        s.key(F4, delay=0.6)
        assert wait_screen(s, FIND_TITLE, tmo=WAIT_S), _screen(s)
        desk.ask()
        _answered(s, desk)
        s.key("z", "q", "j", delay=0.3)
        under = _screen(s)
        s.key(ESC, delay=0.8)
        _told_at_the_turn(s, desk)
        close_box(s, desk)
    assert "zqj" in under and SAID not in under, "Find did not keep its keys:\n" + under


# @scenario SC-callback-says-42
def test_a_dialog_opened_by_a_dialogs_button_opens_as_before(tmp_path):
    """Project > Options, then its Variables button: the second dialog is the
    user's own key too."""
    folder = Folder(tmp_path)
    (folder.ws / "demo.prj").write_text("CMP=\tgcc\nEXENAME=\tdemo\nFILES=\tmain.c\n")
    folder.own_config("[Programming]\nProject : %s\n" % (folder.ws / "demo.prj"))
    with folder.session(filename="main.c") as s:
        s.key(ALT.PROJECT, "o", delay=0.8)
        assert wait_screen(s, "Variables", tmo=WAIT_S), _screen(s)
        s.key("\033v", delay=0.8)
        opened = wait_until(s, lambda: SECOND_BOX in folder.traced(), WAIT_S, what="the second dialog")
        screen = _screen(s)
        s.key(ESC, delay=0.5)
        s.key(ESC, delay=0.5)
    assert opened, "the second dialog did not open:\n" + screen
    assert NOT_ASKED not in folder.traced(), folder.traced()


HEADER = "int b(void);\n"
FOREIGN = "/* another program wrote this */\n" + HEADER


# @scenario SC-callback-says-43
@needs("gcc")
def test_a_header_of_a_later_file_is_asked_about_at_the_key_however_stale_the_first(tmp_path):
    """a.c is stale at every F9 (its time is in the future) and b.c's header has
    an edit and was replaced on disk.  The question comes at the first F9,
    before a compiler runs, and No builds nothing: no notice asks to try
    again, which would never get further."""
    folder = Folder(tmp_path)
    (folder.ws / "h.h").write_text(HEADER)
    (folder.ws / "a.c").write_text("int b(void);\nint main(void) { return b(); }\n")
    (folder.ws / "b.c").write_text("#include \"h.h\"\nint b(void) { return 0; }\n")
    (folder.ws / "demo.prj").write_text("CMP=\tgcc\nEXENAME=\tdemo\nFILES=\ta.c b.c\n")
    folder.own_config("[Programming]\nProject : %s\n" % (folder.ws / "demo.prj"))
    with folder.session(filename="h.h", seed=HEADER) as s:
        s.key(F9, delay=0.8)
        assert wait_until(s, (folder.ws / "demo").exists, WAIT_S, what="the first build"), _screen(s)
        assert wait_screen(s, "0 errors", tmo=WAIT_S), _screen(s)
        later = (folder.ws / "a.o").stat().st_mtime + 3600
        os.utime(folder.ws / "a.c", (later, later))
        built = (folder.ws / "a.o").stat().st_mtime_ns
        s.key("\0331", delay=0.8)
        s.key(" ", delay=0.4)
        other = folder.ws / "other"
        other.write_text(FOREIGN)
        os.replace(other, folder.ws / "h.h")
        s.key(F9, delay=0.8)
        asked = wait_screen(s, "replaced on disk", tmo=WAIT_S)
        s.key("n", delay=0.8)
        assert wait_screen(s, "nothing was built", tmo=WAIT_S), _screen(s)
        after = _screen(s)
    assert asked, "the first F9 did not ask:\n" + after
    assert "Do it again" not in after, after
    assert (folder.ws / "a.o").stat().st_mtime_ns == built, "a file was compiled after No"
    assert (folder.ws / "h.h").read_text() == FOREIGN
    assert NOT_ASKED not in folder.traced(), folder.traced()
