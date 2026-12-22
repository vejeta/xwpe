"""An error told by a callback is shown at the key loop's turn.

A background job that reports an error must not open its box on top of what
the user is typing or reading.  e_error keeps the text when a callback, a
paint replay or a paint tells it, and shows the same box between two keys; a
serious error still ends the editor at once.  The rows ask the piece through
the callback-says seam (XWPE_TEST_FAULT=callback-says:N@k, see we_testseam.h):
the editor holds a fifo (XWPE_UI_HOLD=callback-says-quiet=<fifo>) and the row
writes to it once the window it wants is in front, so no clock decides the
moment.  k is the number of slots that own the screen plus one: 1 on the key
loop, 3 under a dialog (the box and its key read).

  N=1 e_error(text, 0); 4 e_error(text, 1); 5 the same from a paint replay.

Run: WPE_BIN=$PWD/wpe python3 -m pytest -q tests/test_callback_says.py
"""
import os
import signal

import pytest

from desk_work_rig import Desk
from wpe_driver import ALT, WpeSession, wait_screen, wait_trace
from test_desk_work import put_in_front, shown, TAB

SEED = "int main(void) { return 0; }\n"
SAID = "said by a callback"
ESV_SAVED = "ESV saved!"
KEPT = "notice kept for the turn"
TURN_NOTICE = "paint turn notice"
BOX = "modal enter depth=1 an error box"
UNDER_CALLBACK = "modal under a callback"
UNDER_REPLAY = "modal under a paint replay"
SEAM_ERROR = "test callback says kind=1 answer=0"
RETURN = "\r"
ESC = "\033"
ALT_X = "\033x"
F4 = "\033OS"                  # Search > Find
SAVE_QUESTION = "Do you want to save"
SIGTERM_END_S = 20
END_S = 30


class Says(Desk):
    """The fifo and the trace of a callback-says row."""

    def env(self, fault):
        return {"XWPE_UI_TRACE": self.trace,
                "XWPE_UI_HOLD": "callback-says-quiet=%s" % self.fifo,
                "XWPE_TEST_FAULT": fault}


def editor(tmp_path, fault):
    (tmp_path / "main.c").write_text("int main(void){return 0;}\n")
    (tmp_path / "demo.prj").write_text("CMP=\tgcc\nEXENAME=\tdemo\nFILES=\tmain.c\n")
    desk = Says(tmp_path)
    return WpeSession(str(tmp_path), SEED, env_extra=desk.env(fault)), desk


def in_order(text, *needles):
    """True when each needle is in the text after the one before it."""
    at = 0
    for needle in needles:
        found = text.find(needle, at)
        if found < 0:
            return False
        at = found + len(needle)
    return True


def check_opens_at_the_turn(s, desk):
    assert wait_screen(s, SAID), "no box opened:\n%s" % shown(s)
    trace = desk.text()
    assert in_order(trace, KEPT, SEAM_ERROR, TURN_NOTICE, BOX), trace
    assert UNDER_CALLBACK not in trace and UNDER_REPLAY not in trace, trace


def test_an_error_said_by_a_callback_opens_at_the_turn(tmp_path):
    """T-err-1: no key pressed, the box opens; the seam's call came back with
    its own 0 before the box, and no box opened inside the callback."""
    s, desk = editor(tmp_path, "callback-says:1@1")
    with s:
        desk.ask()
        check_opens_at_the_turn(s, desk)
        s.key(RETURN)
        assert SAID not in shown(s)


def test_an_error_said_under_a_dialog_waits_for_it_to_close(tmp_path):
    """T-err-2: no box over the dialog, a letter typed in its field is in it,
    and the box opens when the dialog is closed."""
    s, desk = editor(tmp_path, "callback-says:1@3")
    with s:
        s.key(F4)
        assert wait_screen(s, "Find"), shown(s)
        desk.ask()
        assert wait_trace(s, desk.trace, KEPT), desk.text()
        assert SAID not in "\n".join(s.display(drain=1.0)), shown(s)
        s.key("Z")
        assert "Z" in shown(s), shown(s)
        s.key(ESC)
        assert wait_screen(s, SAID), "the box did not open after the dialog:\n%s" % shown(s)
        assert UNDER_CALLBACK not in desk.text(), desk.text()
        s.key(RETURN)


def test_text_typed_as_a_notice_arrives_is_kept_whole(tmp_path):
    """T-err-3: text typed in one write as the notice is said is in the window
    whole, and the box opens after it."""
    s, desk = editor(tmp_path, "callback-says:1@1")
    with s:
        desk.ask()
        s.burst("foo boo")
        assert wait_screen(s, SAID), shown(s)
        s.key(RETURN)
        assert "foo boo" in shown(s), shown(s)


def test_an_error_said_by_a_paint_replay_opens_at_the_turn(tmp_path):
    """T-err-4: the same from a paint replay."""
    s, desk = editor(tmp_path, "callback-says:5@1")
    with s:
        desk.ask()
        assert wait_screen(s, SAID), "no box opened:\n%s" % shown(s)
        trace = desk.text()
        assert in_order(trace, KEPT, TURN_NOTICE, BOX), trace
        assert UNDER_REPLAY not in trace and UNDER_CALLBACK not in trace, trace
        s.key(RETURN)


@pytest.mark.parametrize("answer", ["y", "n", ESC])
def test_a_serious_error_in_a_callback_still_ends_the_editor(tmp_path, answer):
    """T-err-5: "Serious Error" opens at once, the save question of an edited
    window is asked, and the editor exits with code 1 whatever is answered
    (Yes, No or Cancel); what was answered is still done."""
    s, desk = editor(tmp_path, "callback-says:4@1")
    with s:
        s.key("x")
        desk.ask()
        assert wait_screen(s, "Serious"), shown(s)
        s.key(RETURN)
        assert wait_screen(s, SAVE_QUESTION), "no save question:\n%s" % shown(s)
        s.key(answer)
        assert s.ended_within(END_S) == 1, shown(s)
        saved = (tmp_path / "t.c").read_text().startswith("x")
        assert saved == (answer == "y"), "the answer was not done"


def test_a_kept_notice_is_printed_when_a_signal_ends_the_editor(tmp_path):
    """T-err-6: a notice kept under an open dialog, then SIGTERM: its text is
    on the terminal after the editor is gone."""
    s, desk = editor(tmp_path, "callback-says:1@3")
    with s:
        s.key(F4)
        assert wait_screen(s, "Find"), shown(s)
        desk.ask()
        assert wait_trace(s, desk.trace, KEPT), desk.text()
        os.kill(s.proc.pid, signal.SIGTERM)
        s.ended_within(SIGTERM_END_S)
        assert SAID in shown(s), shown(s)


def test_quitting_shows_a_kept_notice_before_the_save_question(tmp_path):
    """T-err-6b: Alt-X typed in the same burst as the notice: its box opens
    first, then the save question."""
    s, desk = editor(tmp_path, "callback-says:1@1")
    with s:
        s.key("x")
        desk.ask()
        s.burst(ALT_X)
        assert wait_screen(s, SAID), shown(s)
        assert SAVE_QUESTION not in shown(s), shown(s)
        s.key(RETURN)
        assert wait_screen(s, SAVE_QUESTION), shown(s)
        s.key(ESC)


def test_a_second_serious_error_ends_without_a_second_box(tmp_path):
    """T-err-7: one "Serious Error" box; a second one told while it is up
    exits with the reason and the .ESV line, and opens no second box."""
    s, desk = editor(tmp_path, "callback-says:4@1,callback-says-again:4@3")
    with s:
        s.key("x")
        desk.ask()
        assert s.ended_within(END_S) == 1, desk.text()
        assert desk.text().count(BOX) == 1, desk.text()
        assert SAID in shown(s), shown(s)
        assert ESV_SAVED in shown(s), shown(s)


@pytest.mark.parametrize("where", ["file-manager", "project-list", "empty-desk"])
def test_a_notice_opens_with_a_panel_in_front(tmp_path, where):
    """The box opens over the File Manager, a project list and the empty desk
    with no key pressed.  Each reads its keys in a slot of its own, so the
    seam speaks at k = 2 (k = 3 on the empty desk: the bar's highlight and
    its key read)."""
    s, desk = editor(tmp_path, "callback-says:1@3" if where == "empty-desk"
                     else "callback-says:1@2")
    with s:
        put_in_front(s, where)
        desk.ask()
        assert wait_screen(s, SAID), "no box opened:\n%s\n%s" % (shown(s), desk.text())
        s.key(RETURN)
