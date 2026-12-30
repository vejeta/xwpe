"""The question about an edit reply that would empty his file, with the editor's own second of silence.

The reply comes by itself, so the question opens when he did not ask for it: what he types on is kept for his
file and answers nothing, and a y counts only after a quiet second.  The pauses below that second are made at
the user's own pace (wpe_driver.HisPace), so a slow machine does not turn them into answers.
"""
import os

import gui_owner
from build_config import requires
from test_ai_typed_through import SAVE, SEED, environment, says_what_waits, shown
from wpe_driver import ALT, OwnWaySession, wait_box_keys, wait_screen, wait_trace

pytestmark = requires("enable-ai")

REPLY = "I cannot do that\n"
THREE_LINES = SEED + "int b;\nint c;\n"       # a reply of one line would empty it


def session(tmp_path):
    """(the session, the reader of the assistant's trace, its path) with the second of silence kept."""
    env, trace = environment(tmp_path, REPLY, {gui_owner.KEEP_ANSWER_SILENCE: "1"})
    said = str(tmp_path.parent / (tmp_path.name + ".ai"))
    return OwnWaySession(str(tmp_path), THREE_LINES, env_extra=env, filename="t.c"), trace, said


def ask_for_the_edit(s):
    s.key(ALT.AI, delay=1.0)
    s.key("e", delay=1.0)
    s.key("do it", delay=1.0)
    s.key_at_his_pace("\r", pace=0.1)


def open_the_question(s, said):
    """Ask for the edit and press nothing until its question has settled.  It does not wait for the quiet second:
    a row that answers at once, or after it, says so itself."""
    ask_for_the_edit(s)
    assert wait_trace(s, said, gui_owner.box_settled("edit-reply-short"), 60)


def test_the_question_about_a_reply_that_would_empty_his_file_takes_none_of_his_letters(tmp_path):
    """The model's answer brings the question whether to review that reply, and he types on as it stands there:
    the y among his letters says nothing, Esc leaves the reply unapplied and every letter is in his file."""
    s, trace, said = session(tmp_path)
    with s:
        ask_for_the_edit(s)
        wait_box_keys(s, said, gui_owner.box_settled("edit-reply-short"), 60)
        s.key_at_his_pace(*"xyz", pace=0.4)
        assert "answer=" not in trace(), "a letter he typed for his file answered:\n" + shown(s)
        says_what_waits(s, "xyz")
        s.key_at_his_pace("\033", pace=0.8)
        assert wait_screen(s, "xyz" + SEED.strip(), 20), shown(s)
        assert "edit reply declined" in trace(), trace()[-600:]
        assert s.saved_text(SAVE) == "xyz" + THREE_LINES, shown(s)


def test_a_y_as_the_question_opens_answers_nothing_and_the_next_one_opens_the_review(tmp_path):
    """The question comes by itself; a y that falls as it opens is not his answer to it.  The box says to press it
    again, and the same y after a quiet second opens the review."""
    s, trace, said = session(tmp_path)
    with s:
        open_the_question(s, said)
        os.write(s.master_fd, b"y")
        assert wait_screen(s, "Press y again in a second", 10), shown(s)
        assert "answer=" not in trace(), "the y as the box opened answered it:\n" + shown(s)
        assert "Proposed change" not in shown(s), shown(s)
        gui_owner.hold_for(1.4, "a second in which no key is typed")
        s.key("y", delay=1.0)
        assert wait_screen(s, "Proposed change", 20), shown(s)
        s.key("q", delay=1.0)


def test_a_user_who_waits_opens_the_review_with_his_first_y(tmp_path):
    s, trace, said = session(tmp_path)
    with s:
        open_the_question(s, said)
        assert wait_trace(s, said, gui_owner.QUESTION_QUIET, 20), trace()[-600:]
        s.key("y", delay=1.0)
        assert wait_screen(s, "Proposed change", 20), shown(s)
        assert "Press y again" not in shown(s), shown(s)
        s.key("q", delay=1.0)
